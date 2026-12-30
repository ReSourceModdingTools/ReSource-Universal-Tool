// Native counterpart of StudioGui/StudioWindow.cs. Included inside rsr::universal_internal (universal_studio.cpp).
struct StudioProfileUi
{
    const char *group;
    const char *label;
    const char *command;
    const char *inputLabel = "Input file";
    const char *tail = nullptr;
    bool output = true, paired = false, named = false, nameOptional = false;
    bool executable = true; // false: RUT does it itself, without the ReMDL executable and its working folder
};
const StudioProfileUi studioProfilesUi[] = {
    {"Models", "Compile model", "compile", "QC / SMD", nullptr, true, true},
    {"Models", "Compile rig (RRIG)", "compile-rig", "QC file", nullptr, true, true},
    {"Models", "Compile animations (RSEQ + RRIG)", "compile-animation", "QC file", nullptr, true, true},
    {"Models", "Decompile model", "decompile", "Input file", nullptr, true, true},
    {"Models", "Extract animations", "decompile-animation"},
    {"Models", "Normalize animations", "normalize-animation", "Input file", nullptr, true, false, false, false, false},
    {"Advanced", "Export collision", "collision-export"},
    {"Physics", "Simplify collision mesh", "collision-simplify", "Render model or mesh", nullptr, true, false, true,
     true},
    {"Advanced", "Create mixed BVH recipe", "bvh-mixed-create", "Float positions", nullptr, true, false, true},
    {"Advanced", "Export BVH", "bvh-export"},
    {"Advanced", "Inspect BVH", "bvh-inspect", "Input file", nullptr, false},
    {"Physics", "Create ragdoll", "ragdoll-create", "Input file", "QC joint options", true, false, true},
    {"Models", "Generate QC", "qc"},
    {"QC components", "Create sequence", "sequence-create", "Input file", "QC sequence options", true, false, true,
     true},
    {"QC components", "Create weight list", "weightlist-create", "Input file", "Bone and weight pairs", true, false,
     true},
    {"QC components", "Create bodygroup", "bodygroup-create", "Input file", "Alternatives or blank", true, false, true},
    {"QC components", "Create texture group", "texturegroup-create", "Input file", nullptr, true, false, true},
    {"QC components", "Create materials", "materials-create", "Input file", nullptr, true, false, true},
    {"Inspect", "Model metadata", "model-metadata", "Input file", nullptr, false},
    {"Inspect", "Sequence metadata", "sequence-metadata", "Input file", nullptr, false},
    {"Inspect", "Bone declarations", "-definebones", "Input file", nullptr, false},
    {"Inspect", "Custom CLI", "custom", "", nullptr, false}};
const V *studio_ui_field(const V &action, const char *name)
{
    for (auto &f : action["fields"].GetArray())
        if (str(f, "key") == name)
            return &f;
    return nullptr;
}
// Target games and the native outputs each can emit come from the catalog's target field
// (universal_worker.py copies modules/ReMDL/studio/target-profiles.json into it).
struct StudioTargetUi
{
    std::string id, label, title;
    std::vector<std::string> outputs;
};
struct StudioOutputChoiceUi
{
    std::string id, label;
    bool on = false;
};
std::vector<StudioTargetUi> studio_targets(const V &f)
{
    std::vector<StudioTargetUi> out;
    if (f.HasMember("targets") && f["targets"].IsArray())
        for (auto &t : f["targets"].GetArray())
        {
            StudioTargetUi u;
            u.id = str(t, "id");
            u.label = str(t, "label");
            u.title = str(t, "title");
            if (u.id.empty())
                continue;
            if (t.HasMember("outputs") && t["outputs"].IsArray())
                for (auto &o : t["outputs"].GetArray())
                    if (o.IsString())
                        u.outputs.push_back(o.GetString());
            out.push_back(std::move(u));
        }
    return out;
}
std::vector<StudioOutputChoiceUi> studio_output_choices(const V &f)
{
    std::vector<StudioOutputChoiceUi> out;
    if (f.HasMember("outputChoices") && f["outputChoices"].IsArray())
        for (auto &o : f["outputChoices"].GetArray())
        {
            StudioOutputChoiceUi u;
            u.id = str(o, "id");
            u.label = str(o, "label");
            u.on = o.HasMember("default") && o["default"].IsBool() && o["default"].GetBool();
            if (!u.id.empty())
                out.push_back(std::move(u));
        }
    return out;
}
const StudioTargetUi *studio_target(const std::vector<StudioTargetUi> &targets, const std::string &id)
{
    for (const auto &t : targets)
        if (t.id == id)
            return &t;
    return nullptr;
}
std::string studio_output_setting(const std::string &id)
{
    // Not "output-": sessions saved under that name hold RRIG and RSEQ switched off, the old default nobody chose.
    return "make-" + id;
}
std::string &studio_ui_local(State &s, const char *command, const char *field)
{
    return s.values[std::string("studio/") + command + "/@" + field];
}
// The reference is read from the shipped original rather than replacing its examples with generated help.
std::string studio_ui_reference()
{
    try
    {
        return read(root() / "modules/ReMDL/studio/source/StudioGui/CliReference.cs");
    }
    catch (const std::exception &)
    {
        return "ReMDL CLI reference is unavailable in this distribution. "
               "Run Custom CLI with --help for the executable's reference.";
    }
}
std::string studio_ui_help(const V &f)
{
    static const std::string reference = studio_ui_reference();
    auto option = "--" + str(f, "key");
    auto start = reference.find("[\"" + option + "\"] = new(\"");
    if (start != std::string::npos)
    {
        auto description = reference.find("\", \"", start);
        if (description != std::string::npos)
        {
            description += 4;
            auto end = reference.find("\")", description);
            if (end != std::string::npos)
                return reference.substr(description, end - description);
        }
    }
    return str(f, "help");
}
std::vector<std::string> studio_ui_reference_literals(const std::string &line)
{
    std::vector<std::string> result;
    for (size_t i = 0; i < line.size(); ++i)
    {
        if (line[i] != '"')
            continue;
        if (line.compare(i, 3, "\"\"\"") == 0)
        {
            auto end = line.find("\"\"\"", i + 3);
            if (end == std::string::npos)
                break;
            result.push_back(line.substr(i + 3, end - i - 3));
            i = end + 2;
            continue;
        }
        std::string value;
        for (++i; i < line.size(); ++i)
        {
            if (line[i] == '"')
                break;
            if (line[i] == '\\' && i + 1 < line.size())
                value += line[++i];
            else
                value += line[i];
        }
        result.push_back(std::move(value));
    }
    return result;
}
void studio_ui_local_control(std::string &text, const char *id, const char *hint, bool directory = false,
                             bool addFiles = false)
{
    ImGui::PushID(id);
    ImGui::SetNextItemWidth(directory || addFiles ? -(ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x)
                                                  : -1.f);
    ImGui::InputTextWithHint("##value", hint, &text);
    RSR_TUT_TARGET_N("remdl.local.", id);
    if (directory || addFiles)
    {
        ImGui::SameLine();
        if (rsr::browse_icon(directory, nullptr, addFiles ? "Add source files" : "Choose a folder"))
        {
            auto selected = pick(directory);
            if (!selected.empty())
            {
                if (addFiles)
                {
                    if (!text.empty())
                        text += ' ';
                    text += '"' + selected + '"';
                }
                else
                    text = selected;
            }
        }
    }
    ImGui::PopID();
}
#include "universal_studio_workflow.inl"
/* preview=true builds the command line for display only: dirty QC documents are not saved. */
// Workers a run may use when none are asked for: the CPUs and free memory the shared job runner would admit.
unsigned studio_default_workers()
{
    const auto byMemory = std::max<std::size_t>(1, rsr::map::map_memory_budget(0) / rsr::map::map_parallel_min_memory);
    return unsigned(std::min<std::size_t>(std::max(1u, rsr::map::map_available_cpus()), byMemory));
}
std::vector<std::string> studio_ui_invocation(State &s, const StudioProfileUi &p, const V &action, bool preview = false)
{
    std::vector<std::string> result = {"studio"};
    auto &working = studio_ui_local(s, "shared", "working");
    auto &cli = studio_ui_local(s, "shared", "cli");
    if (p.executable && !cli.empty())
    {
        result.push_back("--universal-cli");
        result.push_back(cli);
    }
    if (p.executable && !working.empty())
    {
        result.push_back("--universal-working");
        result.push_back(working);
    }
    auto &extra = studio_ui_local(s, p.command, "extra");
    if (std::string(p.command) == "custom")
    {
        auto words = split(extra);
        if (words.empty())
            throw Error("Enter a ReMDL subcommand or --help.");
        result.insert(result.end(), words.begin(), words.end());
        return result;
    }
    auto *input = studio_ui_field(action, "input");
    if (!input || value(s, *input).empty())
        throw Error("Select an input file.");
    if (!preview && (std::string_view(p.command) == "compile" || std::string_view(p.command) == "append"))
        studio_save_compile_documents(s, action);
    if (p.named && !p.nameOptional)
    {
        auto *name = studio_ui_field(action, "name");
        if (!name || value(s, *name).empty())
            throw Error("Specify a QC fragment name.");
    }
    for (auto required : {"rig", "packed"})
        if ((std::string(p.command) == "decompile-animation" && std::string(required) == "rig") ||
            (std::string(p.command) == "bvh-mixed-create" && std::string(required) == "packed"))
        {
            auto *field = studio_ui_field(action, required);
            if (!field || value(s, *field).empty())
                throw Error(std::string("Select ") +
                            (std::string(required) == "rig" ? "the matching RRIG." : "the packed-position source."));
        }
    if (auto *jobs = studio_ui_field(action, "jobs"); jobs && !value(s, *jobs).empty())
    {
        // ReMDL accepts any positive worker count (Program.cs --jobs); only the integer form is checked here.
        const auto &text = value(s, *jobs);
        int workers = 0;
        const auto parsed = std::from_chars(text.data(), text.data() + text.size(), workers);
        if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || workers < 1)
            throw Error("Workers must be a positive whole number.");
    }
    result.push_back(p.command);
    for (auto &f : action["fields"].GetArray())
    {
        if (flag(f, "positional"))
            continue;
        auto text = value(s, f);
        auto name = str(f, "key");
        if (name == "outputs" || name == "animation-assets")
            continue;
        if (name == "out" && text.empty())
            text = "remdl-output";
        if (name == "out" && !p.executable && path_utf8(text).is_relative())
        {
            const auto folder = working.empty() ? fs::absolute(path_utf8(value(s, *input))).parent_path()
                                                : fs::absolute(path_utf8(working));
            text = path_text(folder / path_utf8(text), false);
        }
        if (name == "jobs" && text.empty())
            text = std::to_string(studio_default_workers());
        if (text.empty() || f["options"].Empty())
            continue;
        if (str(f, "kind") == "boolean")
        {
            if (text == "true")
                result.push_back(f["options"][0].GetString());
            continue;
        }
        result.push_back(f["options"][0].GetString());
        if (flag(f, "multiple"))
        {
            auto words = split(text);
            result.insert(result.end(), words.begin(), words.end());
        }
        else
            result.push_back(text);
    }
    {
        auto *target = studio_ui_field(action, "target");
        const auto targets = target ? studio_targets(*target) : std::vector<StudioTargetUi>{};
        const auto *chosen = target ? studio_target(targets, value(s, *target)) : nullptr;
        if (chosen && !chosen->outputs.empty() && studio_ui_field(action, "outputs"))
        {
            std::string outputs, names;
            bool all = true;
            for (const auto &id : chosen->outputs)
            {
                if (!names.empty())
                    names += ", ";
                names += id;
                if (studio_ui_local(s, "shared", studio_output_setting(id).c_str()) == "true")
                {
                    if (!outputs.empty())
                        outputs += ',';
                    outputs += id;
                }
                else
                    all = false;
            }
            if (outputs.empty())
                throw Error("Select at least one output: " + names + ".");
            // With nothing switched off, 1 compile makes the model, its rig and its animations as the source needs them.
            if (!all)
            {
                result.push_back("--outputs");
                result.push_back(outputs);
            }
        }
    }
    auto options = split(extra);
    if (std::find(options.begin(), options.end(), "--") != options.end())
        throw Error("Enter values after -- in the trailing arguments field.");
    result.insert(result.end(), options.begin(), options.end());
    result.push_back(value(s, *input));
    if (std::string_view(p.command) == "compile" || std::string_view(p.command) == "append")
    {
        const auto &sources = studio_workflow().appended;
        if (sources.empty() && std::string_view(p.command) == "append")
            throw Error("Add at least one source to append.");
        if (!sources.empty())
        {
            result.push_back("--");
            result.insert(result.end(), sources.begin(), sources.end());
        }
    }
    else if (p.tail)
    {
        auto tail = split(studio_ui_local(s, p.command, "tail"));
        if (!tail.empty())
        {
            result.push_back("--");
            result.insert(result.end(), tail.begin(), tail.end());
        }
    }
    return result;
}
// ReMDL page (ui2 M1): model viewport in the centre, properties column with task cards on the right,
// QC source panel on the left (T), log dock and summary bar under the viewport, status bar at the bottom.
}
}
#include "formats/loose_preview.hpp"
#include "formats/collision.hpp"
#include "formats/tf2_model_preview.hpp"
#include "engine/preview_canvas_input.hpp"
namespace rsr
{
namespace universal_internal
{
namespace sui = ::rsr::ui;

const char *const studioTabNames[] = {"Models", "QC", "Physics", "Inspect", "Advanced", "Custom CLI"};
int studio_tab_of(const StudioProfileUi &p)
{
    const std::string_view g = p.group, c = p.command;
    if (c == "custom")
        return 5;
    if (g == "QC components")
        return 1;
    if (g == "Physics")
        return 2;
    if (g == "Inspect")
        return 3;
    if (g == "Advanced")
        return 4;
    return 0;
}
sui::Icon studio_task_icon(std::string_view c)
{
    using I = sui::Icon;
    if (c == "compile")
        return I::Cube;
    if (c == "compile-rig" || c == "-definebones")
        return I::Graph;
    if (c == "compile-animation" || c == "sequence-create")
        return I::Sequence;
    if (c == "decompile")
        return I::Download;
    if (c == "decompile-animation")
        return I::Wave;
    if (c == "collision-export" || c == "bvh-export")
        return I::Upload;
    if (c == "collision-simplify" || c == "bodygroup-create")
        return I::Layers;
    if (c == "bvh-mixed-create")
        return I::Plus;
    if (c == "bvh-inspect")
        return I::Search;
    if (c == "ragdoll-create")
        return I::Link;
    if (c == "weightlist-create")
        return I::Sliders;
    if (c == "texturegroup-create")
        return I::Texture;
    if (c == "materials-create")
        return I::Material;
    if (c == "model-metadata" || c == "sequence-metadata")
        return I::Info;
    if (c == "custom")
        return I::Code;
    return I::File;
}
bool studio_ends_with(const std::string &text, const char *suffix)
{
    const size_t n = std::strlen(suffix);
    if (text.size() < n)
        return false;
    return _strnicmp(text.c_str() + text.size() - n, suffix, n) == 0;
}
int studio_file_kind(const std::string &path)
{
    if (studio_ends_with(path, ".qc") || studio_ends_with(path, ".qci"))
        return 0;
    if (studio_ends_with(path, ".rmdl") || studio_ends_with(path, ".mdl") || studio_ends_with(path, ".rrig") ||
        studio_ends_with(path, ".rseq"))
        return 1;
    if (studio_ends_with(path, ".smd") || studio_ends_with(path, ".dmx"))
        return 2;
    return 3;
}
bool studio_source_model(const std::string &path)
{
    return studio_ends_with(path, ".qc") || studio_ends_with(path, ".smd") || studio_ends_with(path, ".dmx");
}
bool studio_previewable(const std::string &path)
{
    return studio_source_model(path) || studio_ends_with(path, ".rmdl") || studio_ends_with(path, ".mdl");
}
// Whether a task reads this file: the endings its catalog entry names ("*.qc;*.smd" or ".rseq, .mdl").
bool studio_accepts(const V &action, const std::string &path)
{
    // Compile also takes a mesh without a QC file.
    if (str(action, "id") == "compile" && studio_source_model(path))
        return true;
    const auto *input = studio_ui_field(action, "input");
    const auto ending = lower(path_text(path_utf8(path).extension()));
    if (!input || ending.size() < 2)
        return false;
    const auto help = lower(str(*input, "help"));
    for (size_t at = help.find(ending); at != std::string::npos; at = help.find(ending, at + 1))
    {
        const size_t end = at + ending.size();
        const bool starts = at == 0 || !std::isalnum(static_cast<unsigned char>(help[at - 1]));
        if (starts && (end == help.size() || !std::isalnum(static_cast<unsigned char>(help[end]))))
            return true;
    }
    return false;
}
sui::Icon studio_file_icon(const std::string &path)
{
    const int kind = studio_file_kind(path);
    if (studio_ends_with(path, ".rrig"))
        return sui::Icon::Graph;
    if (studio_ends_with(path, ".rseq"))
        return sui::Icon::Sequence;
    return kind == 1 ? sui::Icon::Cube : kind == 2 ? sui::Icon::Layers : sui::Icon::File;
}
// What a line of ReMDL output is. ReMDL starts a warning with "Warning:" and the reason of a failed run with "ReMDL:".
enum class StudioLine
{
    text,
    warning,
    failure
};
StudioLine studio_line(std::string_view line)
{
    const auto starts = [&](std::string_view mark) {
        return line.size() >= mark.size() && _strnicmp(line.data(), mark.data(), mark.size()) == 0;
    };
    return starts("warning:") ? StudioLine::warning : starts("remdl:") ? StudioLine::failure : StudioLine::text;
}

struct StudioFieldUi
{
    const V *field = nullptr;
    std::string key, label, help;
    bool file = false, directory = false, required = false, boolean = false, choice = false;
    std::string *text = nullptr;
};
struct StudioOutputFile
{
    std::string name, path, size;
    sui::Icon icon = sui::Icon::File;
};
struct StudioRecent
{
    std::string path, name, task;
};
struct StudioRefEntry
{
    std::string title, text;
};
/* Transient studio build folder; removed once no preview, rig or sequence list still reads from it. */
struct StudioScratch
{
    fs::path dir;
    ~StudioScratch()
    {
        std::error_code ec;
        if (!dir.empty())
            fs::remove_all(dir, ec);
    }
};
/* A sequence the viewport can play: an RSEQ on disk, decoded against its own source rig. */
struct StudioSequence
{
    LooseAnimation entry;
    std::shared_ptr<const ModelPreview> rig;
    std::shared_ptr<const StudioScratch> scratch;
};
struct StudioPreviewLoad
{
    std::shared_ptr<const ModelPreview> model;
    std::vector<StudioSequence> sequences;
};
/* A command this page put in the shared queue. */
struct StudioRun
{
    std::shared_ptr<State::JobRun> job;
    std::string label, output;
    bool custom = false, started = false, cancelled = false;
};
enum class StudioOutcome
{
    none,
    succeeded,
    failed,
    cancelled
};
struct StudioPageUi
{
    int tab = 0, dockTab = 0;
    bool showRibbon = false, custom = false, qcPanel = false, logDock = false, showCommand = false, followLog = true,
         props = true, maximized = false;
    int cacheAction = -1;
    bool cacheCustom = false;
    size_t cacheValues = 0;
    std::vector<StudioFieldUi> fields;
    int optional = 0;
    std::string description;
    std::string *input = nullptr, *target = nullptr, *extra = nullptr, *tail = nullptr, *working = nullptr;
    std::vector<StudioTargetUi> targets;
    std::vector<StudioOutputChoiceUi> outputChoices;
    std::vector<std::string *> outputFlags;
    bool acceptsOutputs = false;
    std::string lastOutput, outputModel, lastInput, commandLine, commandShown, commandError;
    double commandTime = -100;
    std::vector<StudioRun> jobs; // running and waiting, in queue order
    bool running = false;        // 1 of them runs now
    int waiting = 0;
    StudioOutcome outcome = StudioOutcome::none;
    std::future<size_t> clearing; // removes what a cancelled run left behind
    int runs = 0;
    double lastSeconds = 0;
    std::string runTask, summary;
    int warnings = 0;
    size_t runLogStart = 0;
    std::vector<StudioOutputFile> outputs;
    std::vector<std::uint32_t> lineStarts;
    size_t indexed = 0;
    std::string reference, referenceCommand = "CLI basics", referenceBuilt = "-", referenceFilterBuilt;
    char referenceFilter[64]{};
    std::vector<StudioRefEntry> referenceEntries;
    std::vector<StudioRecent> recents;
    std::string recentSource;
    bool recentsLoaded = false;
    size_t seenPrepared = size_t(-1);
    int seenSelection = -1;
    HWND scene = nullptr;
    bool sceneFailed = false, sceneModel = false;
    std::string sceneError;
    std::string previewPath, pendingPath, modelError;
    std::future<StudioPreviewLoad> pending;
    std::shared_ptr<const ModelPreview> model;
    char hud[128]{};
    std::set<std::uint32_t> lods;
    int skins = 1, skin = 0;
    std::uint32_t lod = 0;
    bool bones = false, boneAxes = false, boneNames = false, grid = true, axes = false, orbit = true,
         cameraDrag = false, cameraFocus = false;
    int inspect = 0, bone = 0, hoverBone = -1;
    SceneShading shading = SceneShading::Solid;
    std::array<float, 3> extent{};
    const void *scenePackages = nullptr;
    std::vector<StudioSequence> sequences;
    int sequence = -1;
    std::future<StudioPreviewLoad> sequencePending;
    std::string sequenceError;
    std::shared_ptr<const AnimationClip> clip;
    double time = 0;
    float speed = 1;
    bool playing = false, motion = false, poseDirty = false, collision = false;
    bool cliKnown = false;
    double cliChecked = -100;
    std::vector<int> profileAction;
    std::vector<std::string> taskKeys;
    bool registered = false, testOpenMore = false;
    bool captureWait = false; // --ui-capture: RUT_CAPTURE_OPEN input not yet opened and previewed
};
StudioPageUi &studio_page()
{
    static StudioPageUi value;
    return value;
}
// ---- tutorials: example files, panels and views a step asks for, and what the steps wait on.
struct StudioTutorialUi
{
    struct Typing
    {
        std::string key, text;
    };
    struct More
    {
        ImGuiStorage *storage;
        ImGuiID id;
        bool open;
    };
    bool prepared = false;
    int more = -1; // "More options" of the next drawn task: 0 closed, 1 open, -1 as it is
    std::vector<More> mores;
    std::vector<Typing> typing;
    double typingStart = -1;
};
StudioTutorialUi &studio_tutorial()
{
    static StudioTutorialUi value;
    return value;
}

void studio_register_keys(StudioPageUi &v)
{
    if (v.registered)
        return;
    v.registered = true;
    namespace k = ::rsr::keys;
    k::declare_scope("remdl", true);
    const unsigned typing = k::BlockWhileTyping;
    auto add = [](const char *id, const char *label, std::vector<std::string> chords, unsigned flags) {
        k::register_action(k::Action{id, label, "ReMDL", "remdl", std::move(chords), flags});
    };
    add("remdl.run", "Run the selected ReMDL task", {"Ctrl+Enter"}, 0);
    add("remdl.cancel", "Cancel the running ReMDL command", {"Escape"}, typing | k::Reserved);
    add("remdl.qc_panel", "Show or hide the QC source panel", {"T"}, typing);
    add("remdl.properties", "Show or hide the ReMDL properties", {"N"}, typing);
    add("remdl.log", "Show or hide the ReMDL log", {}, 0);
    add("remdl.copy_command", "Copy command line", {}, 0);
    add("remdl.follow", "Follow running output", {}, 0);
    add("remdl.command", "Show the ReMDL command line", {}, 0);
    add("remdl.cli_help", "ReMDL CLI help", {}, 0);
    add("remdl.maximize", "Maximize the ReMDL viewport", {"Ctrl+Space"}, typing);
    add("remdl.inspect", "Bone inspect", {"B"}, typing);
    add("remdl.frame", "Frame the model", {"Home"}, typing);
    add("remdl.orbit", "Orbit camera", {"O"}, typing);
    add("remdl.fly", "Fly camera", {"F"}, typing);
    add("remdl.open", "Open a model or QC file", {}, 0);
    add("remdl.new_qc", "New QC from a mesh", {}, 0);
    add("remdl.open_output", "Open the ReMDL output folder", {}, 0);
    add("remdl.clear_log", "Clear the ReMDL log", {}, 0);
    add("remdl.copy_log", "Copy the ReMDL log", {}, 0);
    add("remdl.save_log", "Save the ReMDL log", {}, 0);
    add("remdl.choose_cli", "Choose the ReMDL executable", {}, 0);
    add("remdl.appearance", "ReMDL appearance settings", {}, 0);
    for (const auto &p : studioProfilesUi)
    {
        v.taskKeys.push_back(std::string("remdl.task.") + p.command);
        k::register_action(k::Action{v.taskKeys.back(), std::string("ReMDL ") + p.label, "ReMDL", "remdl", {}, 0});
    }
}
ID3D11Device *studio_device()
{
    /* The page is drawn by the DX11 ImGui backend; its font atlas view leads to the same device
       (no backend in headless tests). */
    auto &io = ImGui::GetIO();
    if (!io.BackendRendererName || !io.Fonts || !io.Fonts->TexRef._TexData)
        return nullptr;
    const ImTextureID id = io.Fonts->TexRef._TexData->TexID;
    if (id == ImTextureID_Invalid)
        return nullptr;
    ID3D11Device *device = nullptr;
    reinterpret_cast<ID3D11ShaderResourceView *>(id)->GetDevice(&device);
    if (device)
        device->Release();
    return device;
}
HWND studio_owner_window()
{
    auto *viewport = ImGui::GetMainViewport();
    return static_cast<HWND>(viewport->PlatformHandleRaw ? viewport->PlatformHandleRaw : viewport->PlatformHandle);
}

void studio_load_recents(State &s, StudioPageUi &v)
{
    v.recentsLoaded = true;
    v.recents.clear();
    auto it = s.values.find("studio/shared/@recent");
    if (it == s.values.end())
        return;
    v.recentSource = it->second;
    std::istringstream in(it->second);
    std::string line;
    while (std::getline(in, line) && v.recents.size() < 6)
    {
        auto tab = line.find('\t');
        if (tab == std::string::npos)
            continue;
        StudioRecent r;
        r.path = line.substr(0, tab);
        r.task = line.substr(tab + 1);
        r.name = path_text(path_utf8(r.path).filename());
        v.recents.push_back(std::move(r));
    }
}
void studio_push_recent(State &s, StudioPageUi &v, const std::string &path, const char *task)
{
    if (!v.recentsLoaded)
        studio_load_recents(s, v);
    std::erase_if(v.recents, [&](const StudioRecent &r) { return !_stricmp(r.path.c_str(), path.c_str()); });
    v.recents.insert(v.recents.begin(), StudioRecent{path, path_text(path_utf8(path).filename()), task});
    if (v.recents.size() > 6)
        v.recents.resize(6);
    std::string text;
    for (const auto &r : v.recents)
    {
        text += r.path;
        text += '\t';
        text += r.task;
        text += '\n';
    }
    if (v.recentSource == text)
        return;
    v.recentSource = text;
    s.values["studio/shared/@recent"] = text;
    shell_save(s);
}
void studio_build_fields(State &s, StudioPageUi &v, const StudioProfileUi &p, const V &action)
{
    v.fields.clear();
    v.optional = 0;
    v.input = v.target = nullptr;
    v.description = v.custom ? "Run a ReMDL subcommand with your own arguments." : str(action, "description");
    v.extra = &studio_ui_local(s, p.command, "extra");
    v.tail = p.tail ? &studio_ui_local(s, p.command, "tail") : nullptr;
    v.working = &studio_ui_local(s, "shared", "working");
    v.targets.clear();
    v.outputChoices.clear();
    v.outputFlags.clear();
    v.acceptsOutputs = !v.custom && studio_ui_field(action, "outputs");
    std::string defaultTarget;
    if (auto *target = v.custom ? nullptr : studio_ui_field(action, "target"))
    {
        v.targets = studio_targets(*target);
        v.outputChoices = studio_output_choices(*target);
        defaultTarget = str(*target, "defaultTarget");
    }
    for (const auto &o : v.outputChoices)
    {
        auto *flag = &studio_ui_local(s, "shared", studio_output_setting(o.id).c_str());
        if (flag->empty())
            *flag = o.on ? "true" : "false";
        v.outputFlags.push_back(flag);
    }
    auto initialized = std::string("studio/") + p.command + "/@initialized";
    if (!s.values.contains(initialized))
    {
        s.values[initialized] = "true";
        *v.extra = v.custom ? "--help" : s.extra;
    }
    if (v.custom)
        return;
    const std::string command = p.command;
    for (const auto &f : action["fields"].GetArray())
    {
        auto name = str(f, "key");
        if (name == "target")
        {
            v.target = &value(s, f);
            continue;
        }
        if (name == "outputs" || name == "animation-assets")
            continue;
        StudioFieldUi u;
        u.field = &f;
        u.key = name;
        u.help = studio_ui_help(f);
        u.text = &value(s, f);
        if (name == "input")
            v.input = u.text;
        u.required = name == "input" || name == "out" || (name == "name" && p.named && !p.nameOptional) ||
                     (name == "rig" && command == "decompile-animation") ||
                     (name == "packed" && command == "bvh-mixed-create");
        u.label = name == "out" ? "Output" : name == "input" ? p.inputLabel : str(f, "label");
        u.file = name == "input" || name == "out" || name == "rig" || name == "vg" || name == "phy" ||
                 name == "packed" || name == "collision-file" || name == "bvh-file" || name == "collision" ||
                 name == "subtract" || name == "events" || name == "modifiers" || name == "blend" ||
                 name == "pose-parameters" || name == "layers" || name == "native";
        u.directory = name == "out";
        u.boolean = str(f, "kind") == "boolean";
        u.choice = str(f, "kind") == "choice";
        if (!u.required)
            ++v.optional;
        v.fields.push_back(std::move(u));
    }
    std::stable_sort(v.fields.begin(), v.fields.end(), [](const StudioFieldUi &a, const StudioFieldUi &b) {
        auto rank = [](const StudioFieldUi &f) {
            return f.key == "input" ? 0 : f.key == "out" ? 1 : 2;
        };
        return rank(a) < rank(b);
    });
    if (v.target && v.target->empty())
        *v.target = defaultTarget;
}

const StudioProfileUi &studio_custom_profile()
{
    return studioProfilesUi[std::size(studioProfilesUi) - 1];
}
void studio_select_profile(State &s, StudioPageUi &v, size_t index)
{
    const auto &p = studioProfilesUi[index];
    v.tab = studio_tab_of(p);
    v.commandTime = -100;
    if (std::string_view(p.command) == "custom")
    {
        v.custom = true;
        return;
    }
    if (index < v.profileAction.size() && v.profileAction[index] >= 0)
    {
        select_action(s, unsigned(v.profileAction[index]));
        v.custom = false;
    }
}
void studio_open_path(State &s, StudioPageUi &v, const V &actions, const std::string &path,
                      const char *preferred = nullptr)
{
    const int kind = studio_file_kind(path);
    const char *want = preferred;
    // Keep the chosen task when it reads this file; else take the first that does, those that need no name first.
    if (!want && (v.custom || !studio_accepts(actions[s.action], path)))
        for (const bool named : {false, true})
            for (size_t i = 0; !want && i < std::size(studioProfilesUi) && i < v.profileAction.size(); ++i)
                if (studioProfilesUi[i].named == named && v.profileAction[i] >= 0 &&
                    studio_accepts(actions[unsigned(v.profileAction[i])], path))
                    want = studioProfilesUi[i].command;
    if (want)
        for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
            if (std::string_view(studioProfilesUi[i].command) == want)
            {
                studio_select_profile(s, v, i);
                break;
            }
    if (auto *field = studio_ui_field(actions[s.action], "input"))
    {
        value(s, *field) = path;
        const auto command = str(actions[s.action], "id");
        for (const auto &profile : studioProfilesUi)
            if (command == profile.command)
            {
                studio_push_recent(s, v, path, profile.label);
                break;
            }
    }
    if (kind == 0)
        studio_workflow().openDocument = studio_source_path(s, path);
    v.cacheAction = -1;
    v.commandTime = -100;
}
void studio_reopen(State &s, StudioPageUi &v, const V &actions, size_t index)
{
    // Copy before opening, which moves the chosen entry to the front.
    const auto entry = v.recents.at(index);
    const char *preferred = nullptr;
    for (const auto &profile : studioProfilesUi)
        if (entry.task == profile.label)
        {
            preferred = profile.command;
            break;
        }
    studio_open_path(s, v, actions, entry.path, preferred);
}
void studio_open_dialog(State &s, StudioPageUi &v, const V &actions)
{
    auto selected = pick();
    if (!selected.empty())
        studio_open_path(s, v, actions, selected);
}
void studio_new_qc(State &s, StudioPageUi &v)
{
    for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
        if (std::string_view(studioProfilesUi[i].command) == "qc")
        {
            studio_select_profile(s, v, i);
            break;
        }
}
// Stops this page's own commands. Commands of other pages in the shared queue go on.
void studio_cancel(State &s, StudioPageUi &v)
{
    for (auto &run : v.jobs)
    {
        const int state = run.job->state.load();
        if (state == State::JobRun::Finished)
            continue;
        run.cancelled = true;
        if (state == State::JobRun::Waiting)
        {
            std::erase_if(s.queue, [&](const auto &item) { return item.run == run.job; });
            continue;
        }
        s.cancel = true;
        if (auto h = s.job.load())
            TerminateJobObject(h, 130);
    }
}
void studio_run(State &s, StudioPageUi &v, const StudioProfileUi &p, const V &action)
{
    try
    {
        auto args = studio_ui_invocation(s, p, action);
        StudioRun run;
        for (size_t i = 1; i + 1 < args.size(); ++i)
            if (args[i] == "--out")
                run.output = args[i + 1];
        if (!run.output.empty() && path_utf8(run.output).is_relative())
        {
            auto working = *v.working;
            if (working.empty() && !v.custom && v.input)
                working = path_text(fs::absolute(path_utf8(*v.input)).parent_path(), false);
            run.output = path_text((working.empty() ? root() : path_utf8(working)) / path_utf8(run.output), false);
        }
        s.error.clear();
        run.custom = v.custom;
        run.label = v.custom ? "Custom CLI" : p.label;
        if (!v.custom && v.input && !v.input->empty())
            studio_push_recent(s, v, studio_source_path(s, *v.input), p.label);
        run.job = enqueue(s, std::move(args));
        if (run.job)
            v.jobs.push_back(std::move(run));
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void studio_open_output(const StudioPageUi &v)
{
    if (!v.lastOutput.empty())
        ShellExecuteW(nullptr, L"open", path_utf8(v.lastOutput).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
void studio_reveal(const std::string &path)
{
    auto args = L"/select,\"" + path_utf8(path).wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
}
void studio_size_text(std::uintmax_t bytes, std::string &out)
{
    char buf[32];
    if (bytes >= 1024ull * 1024 * 1024)
        std::snprintf(buf, sizeof buf, "%.1f GB", double(bytes) / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024ull * 1024)
        std::snprintf(buf, sizeof buf, "%.1f MB", double(bytes) / (1024.0 * 1024));
    else if (bytes >= 1024)
        std::snprintf(buf, sizeof buf, "%llu KB", static_cast<unsigned long long>(bytes / 1024));
    else
        std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    out = buf;
}
/* Runs once when a command finishes: lists the newest files of the output folder and picks the model to preview. */
void studio_scan_outputs(StudioPageUi &v, bool custom)
{
    v.outputs.clear();
    v.outputModel.clear();
    if (v.lastOutput.empty())
        return;
    std::error_code ec;
    const auto folder = path_utf8(v.lastOutput);
    if (!fs::is_directory(folder, ec))
        return;
    struct Item
    {
        fs::path path;
        fs::file_time_type time;
        std::uintmax_t size;
    };
    std::vector<Item> items;
    // The model's QC path can be nested several directories below --out.
    const auto &reported = studio_workflow().runOutputs;
    for (const auto &path : reported)
    {
        fs::directory_entry file(path_utf8(path), ec);
        if (!ec && file.is_regular_file(ec))
            items.push_back({file.path(), file.last_write_time(ec), file.file_size(ec)});
    }
    if (reported.empty() && custom)
        for (fs::directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
             it != end && !ec; it.increment(ec))
        {
            if (!it->is_regular_file(ec))
                continue;
            items.push_back({it->path(), it->last_write_time(ec), it->file_size(ec)});
        }
    std::sort(items.begin(), items.end(), [](const Item &a, const Item &b) { return a.time > b.time; });
    for (const auto &item : items)
    {
        auto text = path_text(item.path, false);
        if (studio_ends_with(text, ".rmdl") || (v.outputModel.empty() && studio_ends_with(text, ".mdl")))
        {
            if (!studio_ends_with(v.outputModel, ".rmdl"))
                v.outputModel = text;
        }
        StudioOutputFile f;
        f.path = text;
        f.name = path_text(item.path.filename());
        studio_size_text(item.size, f.size);
        f.icon = studio_file_icon(text);
        v.outputs.push_back(std::move(f));
    }
}
/* Append-only line index of the shared log; only new bytes are scanned. */
void studio_index_log(State &s, StudioPageUi &v)
{
    std::scoped_lock lock(s.mutex);
    const auto &log = s.log;
    if (log.size() < v.indexed)
    {
        v.lineStarts.clear();
        v.indexed = 0;
        v.runLogStart = 0;
        v.warnings = 0;
    }
    if (v.lineStarts.empty())
        v.lineStarts.push_back(0);
    for (size_t i = v.indexed; i < log.size(); ++i)
        if (log[i] == '\n')
        {
            const size_t begin = v.lineStarts.back();
            if (v.running && begin >= v.runLogStart &&
                studio_line({log.data() + begin, i - begin}) == StudioLine::warning)
                ++v.warnings;
            v.lineStarts.push_back(std::uint32_t(i + 1));
        }
    v.indexed = log.size();
}
unsigned long long studio_ticks(FILETIME time)
{
    return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}
double studio_seconds_since(unsigned long long began)
{
    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);
    return studio_ticks(now) > began ? double(studio_ticks(now) - began) / 1e7 : 0;
}
unsigned long long studio_created(const fs::path &path)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    return GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ? studio_ticks(data.ftCreationTime) : 0;
}
/* ReMDL writes every file of a run as <name>.<32 hex digits>.tmp and moves the whole set into place at the end; when
   that fails it takes the set back. A stopped process cannot, so its unfinished files, and files of the same name it
   had already moved, are removed here. Without unfinished files the set was complete and stays. */
size_t studio_clear_unfinished(const fs::path &folder, unsigned long long since)
{
    const auto unfinished = [](const fs::path &path) {
        const auto id = path.stem().extension().wstring();
        return _wcsicmp(path.extension().c_str(), L".tmp") == 0 && id.size() == 33 &&
               std::all_of(id.begin() + 1, id.end(), [](wchar_t c) { return iswxdigit(c) != 0; });
    };
    std::vector<fs::path> made, leftovers;
    std::error_code ec;
    for (fs::recursive_directory_iterator it(folder, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec))
    {
        std::error_code fileError;
        if (!it->is_regular_file(fileError) || studio_created(it->path()) < since)
            continue;
        (unfinished(it->path()) ? leftovers : made).push_back(it->path());
    }
    size_t removed = 0;
    for (const auto &path : leftovers)
    {
        const auto name = path.stem().stem(); // model.rmdl.<id>.tmp belongs to model.rmdl
        for (const auto &file : made)
            if (file.parent_path() == path.parent_path() && file.stem() == name.stem())
                removed += fs::remove(file, ec);
        removed += fs::remove(path, ec);
    }
    return removed;
}
// The reason ReMDL gave for a failed run: its "ReMDL:" line, else the last line it printed.
std::string studio_failure(const std::string &report)
{
    std::istringstream lines(report);
    std::string line, last, reason;
    while (std::getline(lines, line))
    {
        while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())))
            line.pop_back();
        if (line.empty())
            continue;
        if (studio_line(line) == StudioLine::failure)
            reason = line.substr(line.find(':') + 1);
        last = line;
    }
    if (reason.empty())
        reason = last;
    return reason.substr(std::min(reason.size(), reason.find_first_not_of(' ')));
}
void studio_finish_run(StudioPageUi &v, const StudioRun &run)
{
    const bool cancelled = run.cancelled || run.job->code == 130;
    if (run.started)
    {
        v.lastSeconds = run.job->ended > run.job->began ? double(run.job->ended - run.job->began) / 1e7 : 0;
        ++v.runs;
    }
    v.runTask = run.label;
    v.warnings = 0;
    std::istringstream lines(run.job->report);
    for (std::string line; std::getline(lines, line);)
        v.warnings += studio_line(line) == StudioLine::warning;
    if (cancelled)
    {
        v.outcome = StudioOutcome::cancelled;
        v.summary = run.label + " cancelled";
        if (run.started && !run.output.empty())
            v.clearing = std::async(std::launch::async, [folder = path_utf8(run.output), since = run.job->began,
                                                         before = std::move(v.clearing)]() mutable {
                return (before.valid() ? before.get() : 0) + studio_clear_unfinished(folder, since);
            });
    }
    else if (run.job->code != 0)
    {
        v.outcome = StudioOutcome::failed;
        const auto reason = studio_failure(run.job->report);
        v.summary = run.label + " failed" + (reason.empty() ? "" : ": " + reason);
    }
    else
    {
        v.outcome = StudioOutcome::succeeded;
        v.lastOutput = run.output;
        studio_workflow().runOutputs.clear();
        studio_collect_artifacts(run.job->artifacts);
        studio_scan_outputs(v, run.custom);
        if (!v.outputModel.empty())
            v.previewPath.clear();
        v.summary = v.outputModel.empty() ? run.label + " finished"
                                          : "Compiled " + path_text(path_utf8(v.outputModel).filename());
    }
    if (v.outcome != StudioOutcome::succeeded)
    {
        v.outputs.clear();
        v.outputModel.clear();
        v.lastOutput.clear();
    }
    RSR_TUT_EVENT("remdl.run_finished");
}
void studio_track_run(State &s, StudioPageUi &v)
{
    if (v.clearing.valid() && v.clearing.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        if (const auto removed = v.clearing.get(); removed && v.outcome == StudioOutcome::cancelled)
            v.summary += removed == 1 ? ". 1 unfinished file removed"
                                      : ". " + std::to_string(removed) + " unfinished files removed";
    for (size_t i = 0; i < v.jobs.size();)
    {
        auto &run = v.jobs[i];
        const int state = run.job->state.load();
        // A command that left the queue without running belongs only to this list.
        const bool dropped = state == State::JobRun::Waiting && run.job.use_count() == 1;
        if (state != State::JobRun::Waiting && !run.started)
        {
            run.started = true;
            v.running = true;
            v.runTask = run.label;
            v.runLogStart = v.indexed; // everything read before this command wrote its first line
            v.warnings = 0;
        }
        if (state != State::JobRun::Finished && !dropped)
        {
            ++i;
            continue;
        }
        auto done = std::move(run);
        v.jobs.erase(v.jobs.begin() + std::ptrdiff_t(i));
        done.cancelled |= dropped;
        if (done.started)
        {
            studio_index_log(s, v); // the last lines of this command
            v.running = false;
        }
        studio_finish_run(v, done);
    }
    v.waiting = int(std::count_if(v.jobs.begin(), v.jobs.end(), [](const auto &run) { return !run.started; }));
}
void studio_update_hud(StudioPageUi &v)
{
    // Triangles and bounds come from the geometry the active LOD draws; rigs without geometry use their joints.
    const auto &model = *v.model;
    std::size_t indices = 0;
    std::array<float, 3> low{}, high{};
    bool any = false;
    const auto extend = [&](const PreviewVec3 &p) {
        for (int a = 0; a < 3; ++a)
        {
            low[a] = any ? std::min(low[a], p[a]) : p[a];
            high[a] = any ? std::max(high[a], p[a]) : p[a];
        }
        any = true;
    };
    for (const auto &sub : model.submeshes)
    {
        if (sub.lod != v.lod)
            continue;
        indices += sub.index_count;
        const std::size_t end =
            std::min<std::size_t>(std::size_t(sub.first_index) + sub.index_count, model.indices.size());
        for (std::size_t i = sub.first_index; i < end; ++i)
            if (const auto index = model.indices[i]; index < model.vertices.size())
                extend(model.vertices[index].position);
    }
    if (!any)
        for (const auto &bone : model.bones)
            extend({bone.world[3], bone.world[7], bone.world[11]});
    for (int a = 0; a < 3; ++a)
        v.extent[a] = any ? high[a] - low[a] : 0;
    // Digits grouped by thousands with a space at every level (1 234 567).
    char digits[24], count[32];
    const int n = std::snprintf(digits, sizeof digits, "%llu", static_cast<unsigned long long>(indices / 3));
    int out = 0;
    for (int i = 0; i < n; ++i)
    {
        if (i > 0 && (n - i) % 3 == 0)
            count[out++] = ' ';
        count[out++] = digits[i];
    }
    count[out] = 0;
    std::snprintf(v.hud, sizeof v.hud, "%s tris   %zu bones   X %.2f   Y %.2f   Z %.2f", count, model.bones.size(),
                  v.extent[0], v.extent[1], v.extent[2]);
}
std::vector<StudioSequence> studio_find_sequences(const fs::path &input, std::shared_ptr<const ModelPreview> rig,
                                                  std::shared_ptr<const StudioScratch> scratch)
{
    std::vector<StudioSequence> out;
    for (auto &entry : enumerate_loose_animations(input))
        out.push_back({std::move(entry), rig, scratch});
    return out;
}
/* Preview: loads the newest compiled RMDL, or an input RMDL or MDL, on a worker; the GPU scene is created on
   first use. QC/SMD/DMX sources are built with their sequences; animation mode builds only the rig and sequences
   of an animation source. */
StudioPreviewLoad studio_source_preview(const std::string &source, const std::string &python, bool animation = false)
{
    // A private output root prevents previewing from changing the user's build products.
    // Model and sequence loads run on separate workers; the serial keeps two loads in one tick apart.
    static std::atomic<unsigned> serial{0};
    auto scratch = std::make_shared<StudioScratch>();
    const auto folder = fs::temp_directory_path() /
                        ("rut-remdl-" + std::to_string(GetCurrentProcessId()) + "-" +
                         std::to_string(GetTickCount64()) + "-" + std::to_string(serial.fetch_add(1)));
    if (!fs::create_directory(folder))
        throw Error("Could not reserve a preview folder.");
    scratch->dir = folder;
    std::vector<std::string> args{"studio", "preview-source"};
    if (animation)
        args.push_back("--animation");
    args.push_back(path_text(folder, false));
    args.push_back(source);
    std::string report;
    const int code = process(args, python, &report, nullptr);
    if (code != 0)
        throw Error(report.empty() ? "ReMDL could not build the source preview." : report.substr(0, 1200));
    StudioPreviewLoad out;
    for (const auto &entry : fs::recursive_directory_iterator(folder))
    {
        if (!entry.is_regular_file())
            continue;
        // path_text is UTF-8; path::string() throws for names outside the ANSI code page.
        const auto name = path_text(entry.path(), false);
        if (!animation && !out.model && studio_ends_with(name, ".rmdl"))
            out.model = load_loose_model(entry.path());
        if (animation && !out.model && studio_ends_with(name, ".rrig"))
            out.model = load_loose_rig(entry.path());
    }
    if (!out.model)
        throw Error(animation ? "No rig was produced for this animation source."
                              : "No render model was produced for this source.");
    out.sequences = studio_find_sequences(folder, out.model, scratch);
    return out;
}
/* Rebinds the current model to the scene: package snapshot, then every viewport setting the user chose. */
void studio_bind_scene(State &s, StudioPageUi &v)
{
    const auto &packages = s.ruiPackages;
    v.scenePackages = packages.get();
    auto status = packages && !packages->empty()
                      ? set_scene_model(v.scene, v.model, packages, *packages, v.model->source_guid)
                      : set_scene_model(v.scene, v.model, v.model, {}, 0);
    if (!status.ready)
    {
        v.sceneFailed = true;
        v.sceneError = status.blocker;
        v.sceneModel = false;
        return;
    }
    const bool rebind = v.sceneModel;
    v.sceneModel = true;
    v.collision = false;
    try
    {
        set_scene_model_shading(v.scene, v.shading);
    }
    catch (const std::exception &e)
    {
        v.shading = SceneShading::Textured;
        s.error = e.what();
    }
    set_scene_camera(v.scene, v.orbit ? SceneCameraMode::orbit : SceneCameraMode::free_roam);
    set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    set_scene_model_bones(v.scene, v.bones);
    try
    {
        set_scene_model_lod(v.scene, v.lod);
        set_scene_model_skin(v.scene, std::uint32_t(v.skin));
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
    if (!rebind)
        reset_scene_camera(v.scene);
    v.poseDirty = true;
}
void studio_play_sequence(State &s, StudioPageUi &v, int index)
{
    if (!v.model || index < 0 || size_t(index) >= v.sequences.size())
        return;
    const auto &sequence = v.sequences[size_t(index)];
    if (!sequence.entry.blocker.empty())
    {
        s.error = sequence.entry.blocker;
        return;
    }
    try
    {
        v.clip = load_loose_animation(sequence.entry.path, *sequence.rig, *v.model);
        v.sequence = index;
        v.playing = true;
        v.time = 0;
        v.poseDirty = true;
    }
    catch (const std::exception &e)
    {
        s.error = e.what();
    }
}
void studio_update_preview(State &s, StudioPageUi &v)
{
    if (!v.sceneModel)
    {
        v.clip.reset();
        v.collision = false;
        v.bone = 0;
    }
    if (v.pending.valid() && v.pending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        v.sequences.clear();
        v.sequence = -1;
        try
        {
            auto load = v.pending.get();
            v.model = std::move(load.model);
            v.sequences = std::move(load.sequences);
            v.modelError.clear();
        }
        catch (const std::exception &e)
        {
            v.model.reset();
            v.modelError = e.what();
        }
        v.sceneModel = false;
        v.sceneFailed = false;
        v.clip.reset();
        v.collision = false;
        v.bone = 0;
        v.hoverBone = -1;
        v.lod = 0;
        v.skin = 0;
        v.lods.clear();
        v.skins = 1;
        v.hud[0] = 0;
        v.extent = {};
        if (v.model)
        {
            for (const auto &sub : v.model->submeshes)
                v.lods.insert(sub.lod);
            if (!v.lods.empty())
                v.lod = *v.lods.begin();
            v.skins = std::max(1, int(v.model->skin_families.size()));
            // A rig without geometry is only visible through its bones.
            v.bones = v.model->vertices.empty();
            studio_update_hud(v);
        }
    }
    if (v.sequencePending.valid() && v.sequencePending.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            auto load = v.sequencePending.get();
            v.sequenceError.clear();
            const size_t first = v.sequences.size();
            for (auto &sequence : load.sequences)
                v.sequences.push_back(std::move(sequence));
            if (v.sequences.size() == first)
                v.sequenceError = "The animation source produced no sequences.";
            else
                studio_play_sequence(s, v, int(first));
        }
        catch (const std::exception &e)
        {
            v.sequenceError = e.what();
            s.error = e.what();
        }
    }
    // The input resolves against the working folder; it is re-resolved only when either string changes.
    static const std::string none;
    static std::string resolvedInput, resolvedWorking, resolved;
    const std::string *candidate = nullptr;
    if (!v.outputModel.empty())
        candidate = &v.outputModel;
    else if (v.input && !v.custom && studio_previewable(*v.input))
    {
        const std::string &working = v.working ? *v.working : none;
        if (resolved.empty() || resolvedInput != *v.input || resolvedWorking != working)
        {
            resolvedInput = *v.input;
            resolvedWorking = working;
            resolved = studio_source_path(s, *v.input);
        }
        candidate = &resolved;
    }
    if (!candidate)
    {
        if (!v.previewPath.empty() && !v.pending.valid())
        {
            v.previewPath.clear();
            v.model.reset();
            v.modelError.clear();
            v.sceneModel = false;
            v.sequences.clear();
            v.sequence = -1;
            if (v.scene)
                clear_scene_view(v.scene);
        }
        return;
    }
    if (*candidate != v.previewPath && !v.pending.valid())
    {
        if (studio_source_model(*candidate) && ImGui::IsAnyItemActive())
            return;
        v.previewPath = *candidate;
        std::error_code ec;
        v.model.reset();
        v.modelError.clear();
        v.sceneModel = false;
        v.sequences.clear();
        v.sequence = -1;
        if (v.scene)
            clear_scene_view(v.scene);
        if (!fs::is_regular_file(path_utf8(v.previewPath), ec))
        {
            v.model.reset();
            v.modelError = "File unavailable: " + v.previewPath;
            v.sceneModel = false;
            return;
        }
        // RSEQs a compile reported next to this model are its sequences.
        std::vector<std::string> compiled;
        if (*candidate == v.outputModel)
            for (const auto &path : studio_workflow().runOutputs)
                if (studio_ends_with(path, ".rseq"))
                    compiled.push_back(path);
        v.pending =
            std::async(std::launch::async, [path = v.previewPath, python = s.python, compiled]() -> StudioPreviewLoad {
                if (studio_source_model(path))
                    return studio_source_preview(path, python);
                const auto file = path_utf8(path);
                StudioPreviewLoad out;
                if (studio_ends_with(path, ".mdl"))
                    out.model = std::make_shared<const ModelPreview>(preview_tf2_model_file(file));
                else
                    out.model = load_loose_model(file);
                for (const auto &rseq : compiled)
                {
                    auto found = studio_find_sequences(path_utf8(rseq), out.model, nullptr);
                    for (auto &f : found)
                        out.sequences.push_back(std::move(f));
                }
                return out;
            });
    }
    if (v.model && !v.scene)
    {
        if (auto *device = studio_device())
        {
            v.scene = create_offscreen_scene_view(studio_owner_window(), 0x5D1D, device);
            v.sceneFailed = !v.scene;
            v.sceneError = v.scene ? "" : scene_creation_error();
        }
    }
    if (v.model && v.scene && !v.sceneFailed && (!v.sceneModel || v.scenePackages != s.ruiPackages.get()))
        studio_bind_scene(s, v);
}
void studio_build_reference(StudioPageUi &v, const V &actions)
{
    v.referenceBuilt = v.referenceCommand;
    v.referenceFilterBuilt = v.referenceFilter;
    v.referenceEntries.clear();
    std::istringstream examples(v.reference);
    std::string line;
    bool matched = false;
    const std::string opener = "new(\"" + v.referenceCommand + "\"";
    while (std::getline(examples, line))
    {
        if (line.find(opener) != std::string::npos)
        {
            auto words = studio_ui_reference_literals(line);
            if (words.size() > 1)
            {
                v.referenceEntries.push_back({"Example", words[1]});
                matched = true;
            }
        }
        else if (matched && line.find("After --") != std::string::npos)
        {
            auto words = studio_ui_reference_literals(line);
            if (!words.empty())
                v.referenceEntries.push_back({"", words[0]});
            matched = false;
        }
        else if (matched && line.find("new(\"") != std::string::npos)
            matched = false;
    }
    const V *chosen = nullptr;
    for (auto &candidate : actions.GetArray())
        if (str(candidate, "id") == v.referenceCommand)
            chosen = &candidate;
    const std::string filter = v.referenceFilter;
    if (chosen)
    {
        for (auto &f : (*chosen)["fields"].GetArray())
        {
            auto help = studio_ui_help(f);
            auto syntax = "--" + str(f, "key");
            if (!filter.empty() && help.find(filter) == std::string::npos && syntax.find(filter) == std::string::npos)
                continue;
            if (flag(f, "positional"))
                syntax = str(f, "label");
            v.referenceEntries.push_back({syntax, help});
        }
    }
    else if (v.referenceEntries.empty())
        v.referenceEntries.push_back(
            {"", "Choose a command to see its options. Quote paths and values that contain spaces. "
                 "Custom CLI with --help prints the full executable reference."});
}
const char *studio_key_label(const char *id, std::string &storage)
{
    storage = ::rsr::keys::label(id);
    return storage.empty() ? nullptr : storage.c_str();
}
void studio_menu_toggle(const char *label, const char *id, bool *value)
{
    std::string keys;
    if (ImGui::MenuItem(label, studio_key_label(id, keys), *value))
        *value = !*value;
}
#include "universal_studio_layout.inl"
bool studio_task_card(const char *id, sui::Icon icon, const char *label, const char *detail, bool selected)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    auto *d = ImGui::GetWindowDrawList();
    const float w = std::max(1.f, ImGui::GetContentRegionAvail().x), lh = ImGui::GetTextLineHeight(),
                textX = m.space_m + lh + m.space_m;
    const bool showDetail = selected && detail && *detail;
    ImFont *smallFont = nullptr;
    float smallSize = 0, detailH = 0;
    const float wrap = std::max(40.f, w - textX - m.space_m);
    if (showDetail)
    {
        sui::push_font_small();
        smallFont = ImGui::GetFont();
        smallSize = ImGui::GetFontSize();
        detailH = ImGui::CalcTextSize(detail, nullptr, false, wrap).y;
        sui::pop_font();
    }
    const float labelH = ImGui::CalcTextSize(label, nullptr, false, wrap).y;
    const float h =
        std::max(showDetail ? 54 * m.scale : m.row_h, m.space_s * 2 + labelH + (showDetail ? m.space_xs + detailH : 0));
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, {w, h});
    const bool hovered = ImGui::IsItemHovered();
    if (selected)
        d->AddRectFilled(p, {p.x + w, p.y + h}, t.accent_soft, m.radius_m);
    else if (hovered)
        d->AddRectFilled(p, {p.x + w, p.y + h}, t.hover, m.radius_m);
    const float top = showDetail ? p.y + m.space_s : p.y + (h - labelH) * .5f;
    sui::draw_icon(d, icon, {p.x + m.space_m + lh * .5f, top + lh * .5f}, lh * .82f, selected ? t.accent : t.dim);
    d->AddText(ImGui::GetFont(), lh, {p.x + textX, top}, t.text, label, nullptr, wrap);
    if (showDetail)
        d->AddText(smallFont, smallSize, {p.x + textX, top + labelH + m.space_xs}, t.dim, detail, nullptr, wrap);
    return clicked;
}

void studio_header(State &s, StudioPageUi &v, const V &actions, const StudioProfileUi &p, const V &action)
{
    const auto &m = sui::met();
    sui::Module next = sui::Module::ReMDL;
    std::string keys;
    const float z = m.scale;
    ImGui::BeginChild("menubar", {0, std::max(28 * z, ImGui::GetFrameHeight() + 4 * z)}, 0,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::SetCursorPos({8 * z, 2 * z});
    sui::compact_module_dropdown(sui::Module::ReMDL, &next);
    RSR_TUT_TARGET("remdl.module");
    module_context_menu(s, sui::Module::ReMDL);
    ImGui::SameLine(0, 12 * z);
    ImGui::SetCursorPosY(0);
    if (sui::header_menu_begin("File"))
    {
        if (ImGui::MenuItem("Open file..."))
            studio_open_dialog(s, v, actions);
        if (ImGui::MenuItem("New QC"))
            studio_new_qc(s, v);
        if (ImGui::BeginMenu("Recent", !v.recents.empty()))
        {
            for (size_t i = 0; i < v.recents.size(); ++i)
            {
                const auto &entry = v.recents[i];
                ImGui::PushID(int(i));
                const bool open = ImGui::MenuItem(entry.name.c_str(), entry.task.c_str());
                ImGui::SetItemTooltip("%s", entry.path.c_str());
                ImGui::PopID();
                if (open)
                {
                    studio_reopen(s, v, actions, i);
                    break;
                }
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Open output folder", nullptr, false, !v.lastOutput.empty()))
            studio_open_output(v);
        if (ImGui::MenuItem("Copy output"))
        {
            std::scoped_lock lock(s.mutex);
            ImGui::SetClipboardText(s.log.c_str());
        }
        if (ImGui::MenuItem("Save output..."))
        {
            auto selected = pick(false, true);
            if (!selected.empty())
            {
                std::scoped_lock lock(s.mutex);
                write(path_utf8(selected), s.log);
            }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Choose ReMDL executable..."))
        {
            auto selected = pick();
            if (!selected.empty())
            {
                studio_ui_local(s, "shared", "cli") = selected;
                v.cliChecked = -100;
            }
        }
        if (ImGui::MenuItem("Appearance settings"))
            switch_module(s, sui::Module::Settings);
        RSR_TUT_TARGET("remdl.file.appearance");
        sui::header_menu_end();
    }
    ImGui::SameLine(0, 2 * z);
    if (sui::header_menu_begin("Task"))
    {
        const int customTab = int(std::size(studioTabNames)) - 1;
        for (int tab = 0; tab <= customTab; ++tab)
        {
            if (tab == customTab)
            {
                if (ImGui::MenuItem("Custom CLI", studio_key_label(v.taskKeys.back().c_str(), keys), v.custom))
                    studio_select_profile(s, v, std::size(studioProfilesUi) - 1);
                continue;
            }
            if (!ImGui::BeginMenu(studioTabNames[tab]))
                continue;
            for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
            {
                const auto &candidate = studioProfilesUi[i];
                if (studio_tab_of(candidate) != tab || v.profileAction[i] < 0)
                    continue;
                if (ImGui::MenuItem(candidate.label, nullptr, !v.custom && &candidate == &p))
                    studio_select_profile(s, v, i);
            }
            ImGui::EndMenu();
        }
        ImGui::Separator();
        if (ImGui::MenuItem(v.custom ? "Run ReMDL" : p.label, studio_key_label("remdl.run", keys)))
            studio_run(s, v, p, action);
        if (ImGui::MenuItem("Cancel", studio_key_label("remdl.cancel", keys), false, !v.jobs.empty()))
            studio_cancel(s, v);
        sui::header_menu_end();
    }
    ImGui::SameLine(0, 2 * z);
    if (sui::header_menu_begin("View"))
    {
        studio_menu_toggle("QC source", "remdl.qc_panel", &v.qcPanel);
        studio_menu_toggle("Properties", "remdl.properties", &v.props);
        RSR_TUT_CONTROL("remdl.view.properties");
        studio_menu_toggle("Log", "remdl.log", &v.logDock);
        studio_menu_toggle("Command line", "remdl.command", &v.showCommand);
        RSR_TUT_CONTROL("remdl.view.command");
        if (ImGui::MenuItem("CLI help", nullptr, v.logDock && v.dockTab == 1))
        {
            v.logDock = !(v.logDock && v.dockTab == 1);
            v.dockTab = 1;
        }
        studio_menu_toggle("Maximize viewport", "remdl.maximize", &v.maximized);
        RSR_TUT_CONTROL("remdl.view.maximize");
        ImGui::Separator();
        if (ImGui::MenuItem("All modules"))
            s.shellGridRequest = true;
        if (ImGui::MenuItem("ReSource Home"))
        {
            s.page = HomePage;
            s.focus = true;
        }
        ImGui::Separator();
        ImGui::MenuItem("Follow running output", nullptr, &v.followLog);
        RSR_TUT_CONTROL("remdl.view.follow");
        sui::header_menu_end();
    }
    RSR_TUT_CONTROL("remdl.menu.view");
    ImGui::SameLine(0, 2 * z);
    if (sui::header_menu_begin("Help"))
    {
        if (ImGui::MenuItem("CLI help"))
        {
            v.logDock = true;
            v.dockTab = 1;
            v.referenceCommand = v.custom ? "CLI basics" : p.command;
        }
        if (ImGui::MenuItem("Command palette"))
            sui::palette::open();
        sui::header_menu_end();
    }
    RSR_TUT_TARGET_WINDOW("remdl.menubar");
    ImGui::EndChild();
    if (next != sui::Module::ReMDL)
        switch_module(s, next);
}
void studio_welcome(State &s, StudioPageUi &v, const V &actions)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const float z = m.scale, rowH = 34 * z;
    const size_t shown = std::min<size_t>(v.recents.size(), 3);
    const ImVec2 origin = ImGui::GetCursorPos(), avail = ImGui::GetContentRegionAvail();
    const float cx = origin.x + avail.x * .5f;
    const float w = std::clamp(avail.x - 16 * z, 120 * z, 460 * z);
    const float lh = ImGui::GetTextLineHeight();
    struct Row
    {
        const char *task, *taskEnd;
        float taskW, nameW, height;
    };
    Row rows[3]{};
    float cardH = 50 * z + (shown ? 0.f : rowH);
    for (size_t i = 0; i < shown; ++i)
    {
        auto &row = rows[i];
        const auto &entry = v.recents[i];
        // Task labels are shown without their parenthesised detail, e.g. "(RSEQ + RRIG)".
        const auto detail = entry.task.find(" (");
        row.task = entry.task.c_str();
        row.taskEnd = row.task + (detail == std::string::npos || detail == 0 ? entry.task.size() : detail);
        const float room = std::max(32 * z, w - 36 * z - lh - m.space_s);
        row.taskW = std::min(ImGui::CalcTextSize(row.task, row.taskEnd).x, room * .55f);
        row.nameW = std::max(16 * z, room - row.taskW - 8 * z);
        row.height =
            std::max(rowH, 8 * z + std::max(ImGui::CalcTextSize(entry.name.c_str(), nullptr, false, row.nameW).y,
                                            ImGui::CalcTextSize(row.task, row.taskEnd, false, row.taskW).y));
        cardH += row.height;
    }
    const bool compact = avail.y < 224 * z + cardH;
    const float headingH = (compact ? 0 : 96) * z;
    const float top = origin.y + std::max(0.f, (avail.y - headingH - 127 * z - cardH) * .5f - 34 * z);
    if (!compact)
    {
        const ImVec2 a = ImGui::GetCursorScreenPos(), center(a.x + avail.x * .5f, a.y + top - origin.y + 36 * z);
        auto *draw = ImGui::GetWindowDrawList();
        draw->AddCircleFilled(center, 36 * z, t.accent_soft);
        sui::draw_icon(draw, sui::Icon::Download, center, 26 * z, t.accent);
    }
    auto centered = [&](const char *text, float y, ImU32 color) {
        ImGui::SetCursorPos({std::max(origin.x, cx - ImGui::CalcTextSize(text).x * .5f), y});
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    };
    const float y = top + headingH;
    sui::push_font_semibold();
    centered("Drop a model to start", y, t.text);
    sui::pop_font();
    centered(avail.x >= ImGui::CalcTextSize("QC, SMD or RMDL files. Or pick a task on the right.").x
                 ? "QC, SMD or RMDL files. Or pick a task on the right."
                 : "QC, SMD or RMDL files.",
             y + 33 * z, t.dim);
    const float wButtons = std::min(avail.x, 248 * z);
    ImGui::SetCursorPos({cx - wButtons * .5f, y + 67 * z});
    if (sui::primary_button("Open file", sui::Icon::Folder, {wButtons * .5f - 2 * z, 38 * z}))
        studio_open_dialog(s, v, actions);
    ImGui::SameLine(0, 10 * z);
    if (sui::secondary_button("New QC", sui::Icon::File, {wButtons * .5f - 8 * z, 38 * z}))
        studio_new_qc(s, v);

    ImGui::SetCursorPos({origin.x + (avail.x - w) * .5f, y + 127 * z});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, sui::with_alpha(t.panel, .85f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10 * z);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {18 * z, 8 * z});
    ImGui::BeginChild("recent", {w, cardH}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGui::SetCursorPosY(18 * z);
    sui::push_font_small();
    ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
    ImGui::TextUnformatted("RECENT");
    ImGui::PopStyleColor();
    sui::pop_font();
    ImGui::SetCursorPosY(40 * z);
    auto *d = ImGui::GetWindowDrawList();
    int open = -1;
    if (!shown)
        ImGui::TextDisabled("No recent files");
    for (size_t i = 0; i < shown; ++i)
    {
        const auto &r = v.recents[i];
        ImGui::PushID(int(i));
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rw = ImGui::GetContentRegionAvail().x;
        const auto &row = rows[i];
        if (ImGui::Selectable("##recent", false, 0, {rw, row.height}))
            open = int(i);
        ImGui::SetItemTooltip("%s", r.path.c_str());
        const float yText = p.y + (row.height > rowH ? 4 * z : (rowH - lh) * .5f);
        sui::draw_icon(d, studio_file_icon(r.path), {p.x + lh * .5f, p.y + rowH * .5f}, lh * .8f, t.dim);
        d->AddText(ImGui::GetFont(), lh, {p.x + lh + m.space_s, yText}, t.text, r.name.c_str(), nullptr, row.nameW);
        d->AddText(ImGui::GetFont(), lh, {p.x + rw - row.taskW, yText}, t.faint, row.task, row.taskEnd, row.taskW);
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    RSR_TUT_TARGET_WINDOW("remdl.welcome");
    if (open >= 0)
        studio_reopen(s, v, actions, size_t(open));
}
void studio_viewport(State &s, StudioPageUi &v, const V &actions, float height)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    ImGui::BeginChild("viewport", {0, height}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const auto viewportSize = ImGui::GetContentRegionAvail();
    if (!v.sceneModel)
        studio_background(ImGui::GetCursorScreenPos(), viewportSize, v.grid);
    studio_preview_header(s, v);
    RSR_TUT_TARGET_RECT("remdl.pvhead", ImGui::GetWindowPos(),
                        ImVec2(ImGui::GetWindowPos().x + viewportSize.x,
                               ImGui::GetWindowPos().y + ImGui::GetCursorPosY()));
    const float top = std::max(68 * m.scale, ImGui::GetCursorPosY());
    height = std::max(1.f, height - top);
    ImGui::SetCursorPos({8 * m.scale, top + 8 * m.scale});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, m.scale});
    ImGui::BeginChild("ribbon", {34 * m.scale, std::max(1.f, height - 8 * m.scale)}, 0, ImGuiWindowFlags_NoBackground);

    if (studio_tool("orbit", sui::Icon::Eye, "Orbit  O", v.orbit, true))
    {
        v.orbit = true;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::orbit);
    }
    RSR_TUT_CONTROL("remdl.tool.orbit");
    if (studio_tool("fly", sui::Icon::Camera, "Fly  F", !v.orbit, true))
    {
        v.orbit = false;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::free_roam);
    }
    RSR_TUT_CONTROL("remdl.tool.fly");
    sui::ribbon_gap();
    if (studio_tool("inspect", sui::Icon::Graph, "Bone inspect  B   Click a joint to select it", v.inspect == 1, true))
        v.inspect = v.inspect == 1 ? 0 : 1;
    RSR_TUT_CONTROL("remdl.tool.inspect");
    sui::ribbon_gap();
    if (studio_tool("frame", sui::Icon::Target, "Frame model  Home", false, true) && v.scene)
        reset_scene_camera(v.scene);
    RSR_TUT_CONTROL("remdl.tool.frame");
    RSR_TUT_TARGET_WINDOW("remdl.ribbon");
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::SetCursorPos({48 * m.scale, top});
    const bool welcome = !v.custom && (!v.input || v.input->empty()) && v.previewPath.empty();
    const float canvasW =
        std::max(1.f, viewportSize.x - (welcome && viewportSize.x > 360 * m.scale ? 96 : 48) * m.scale);
    ImGui::BeginChild("canvas", {canvasW, height}, 0,
                      ImGuiWindowFlags_NoBackground |
                          (welcome ? 0 : ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse));
    const ImVec2 size = ImGui::GetContentRegionAvail();
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    auto *d = ImGui::GetWindowDrawList();
    const bool showModel = v.model && v.scene && v.sceneModel && size.x > 8 && size.y > 8;
    if (showModel)
    {
        if (auto *srv = render_scene_canvas(v.scene, unsigned(size.x), unsigned(size.y)))
        {
            // The canvas owns its drag (shared ReSearch behaviour); a passive image let ImGui move the window instead.
            const auto item = ::rsr::preview_scene_canvas((ImTextureID)(uintptr_t)srv, size);
            auto &io = ImGui::GetIO();
            const std::array<float, 2> lo{origin.x, origin.y}, hi{origin.x + size.x, origin.y + size.y};
            const bool hovered = item.hovered && !scene_overlay_wants_mouse(v.scene, lo, hi);
            const bool roamLook = scene_view_status(v.scene).camera == SceneCameraMode::free_roam;
            const ImGuiMouseButton lookButton =
                ::rsr::free_roam_look_button() ? ImGuiMouseButton_Right : ImGuiMouseButton_Left;
            if (hovered &&
                (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
            {
                v.cameraFocus = true;
                if (!roamLook || ImGui::IsMouseClicked(lookButton))
                    v.cameraDrag = true;
            }
            if (roamLook ? !ImGui::IsMouseDown(lookButton)
                         : (!ImGui::IsMouseDown(ImGuiMouseButton_Left) && !ImGui::IsMouseDown(ImGuiMouseButton_Right)))
                v.cameraDrag = false;
            if (ImGui::IsKeyPressed(ImGuiKey_Escape, false) ||
                ((ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)) &&
                 !hovered))
                v.cameraFocus = false;
            // Bone picking while the skeleton or bone inspect is shown: the joint (or link) nearest the cursor
            // within half a list row is hovered; a click without a drag selects it and opens bone inspect.
            const bool hasBones = v.model && !v.model->bones.empty();
            v.hoverBone = hasBones && (v.bones || v.inspect == 1) && hovered && !v.cameraDrag
                              ? scene_pick_bone(v.scene, lo, hi, {io.MousePos.x, io.MousePos.y}, m.row_h * .5f)
                              : -1;
            if (v.hoverBone >= 0 && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                io.MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < io.MouseDragThreshold * io.MouseDragThreshold)
            {
                v.bone = v.hoverBone;
                v.inspect = 1;
            }
            SceneCanvasInput input{};
            input.seconds = io.DeltaTime;
            input.boost = ::rsr::keys::held("camera.boost");
            if (hovered)
                input.wheel = io.MouseWheel;
            if (v.cameraDrag && !io.WantTextInput)
            {
                const ImVec2 look = roamLook ? ::rsr::free_roam_look_delta() : io.MouseDelta;
                input.look_x = look.x;
                input.look_y = look.y;
            }
            if (!v.orbit && v.cameraFocus && ::rsr::preview_scene_keyboard_allowed(item.active))
            {
                namespace k = ::rsr::keys;
                input.forward = float(k::down("camera.forward")) - float(k::down("camera.backward"));
                input.right = float(k::down("camera.right")) - float(k::down("camera.left"));
                input.up = float(k::down("camera.up")) - float(k::down("camera.down"));
            }
            scene_canvas_input(v.scene, input);
            const bool inspecting = v.inspect == 1 && hasBones;
            SceneBoneOverlay overlay;
            overlay.skeleton = v.bones || inspecting;
            overlay.axes = v.boneAxes;
            overlay.names = v.boneNames;
            overlay.selected = inspecting ? v.bone : -1;
            overlay.hovered = v.hoverBone;
            overlay.joint_radius = m.space_xs;
            overlay.line_width = m.strip_h;
            set_scene_bone_overlay(v.scene, overlay);
            draw_scene_overlay(v.scene, lo, hi);
            if (hovered && !v.cameraDrag && v.hoverBone < 0)
            {
                if (roamLook)
                    ImGui::SetItemTooltip("%s%s%s", v.inspect == 1 ? "Click a joint to inspect it   " : "",
                                          lookButton == ImGuiMouseButton_Right ? "Right-drag" : "Left-drag",
                                          v.inspect == 1 ? " to look"
                                                         : " to look   WASD and QE to move   Wheel for speed");
                else
                    ImGui::SetItemTooltip("%s", v.inspect == 1
                                                    ? "Click a joint to inspect it   Drag to move the camera"
                                                    : "Drag to orbit   Wheel to zoom");
            }
        }
        if (v.hud[0])
        {
            sui::push_font_mono();
            const ImVec2 ts = ImGui::CalcTextSize(v.hud);
            const ImVec2 a(origin.x + size.x - ts.x - m.space_m * 2 - m.space_m, origin.y + m.space_m);
            d->AddRectFilled(a, {a.x + ts.x + m.space_m * 2, a.y + ts.y + m.space_s * 2},
                             sui::with_alpha(t.panel, .85f), m.radius_s);
            d->AddText({a.x + m.space_m, a.y + m.space_s}, t.dim, v.hud);
            RSR_TUT_TARGET_RECT("remdl.readout", a, ImVec2(a.x + ts.x + m.space_m * 2, a.y + ts.y + m.space_s * 2));
            sui::pop_font();
        }
    }
    else
    {
        const bool hasInput = v.custom || (v.input && !v.input->empty());
        if (!hasInput && v.previewPath.empty())
            studio_welcome(s, v, actions);
        else
        {
            const char *title = v.pending.valid()       ? "Loading preview"
                                : !v.modelError.empty() ? "Preview unavailable"
                                : v.sceneFailed         ? "Preview unavailable"
                                                        : nullptr;
            std::string body;
            if (v.pending.valid())
                body = path_text(path_utf8(v.previewPath).filename());
            else if (!v.modelError.empty())
                body = v.modelError;
            else if (v.sceneFailed)
                body = v.sceneError;
            else if (v.custom)
            {
                title = "Custom CLI";
                body = "Output appears in the log below.";
            }
            else if (v.input && !v.input->empty())
            {
                title = nullptr;
                body = path_text(path_utf8(*v.input).filename());
            }
            const char *line2 =
                title ? nullptr
                      : (v.input && studio_previewable(*v.input) ? "Loading the model preview"
                                                                 : "The model appears here after you compile it.");
            const float disc = 64 * m.scale;
            const ImVec2 c(origin.x + size.x * .5f, origin.y + size.y * .34f);
            d->AddCircleFilled(c, disc * .5f, t.raised);
            sui::draw_icon(d, v.input && !v.input->empty() ? studio_file_icon(*v.input) : sui::Icon::Code, c,
                           disc * .42f, t.accent);
            sui::push_font_semibold();
            const char *heading = title ? title : body.c_str();
            ImVec2 ts = ImGui::CalcTextSize(heading);
            d->AddText({c.x - ts.x * .5f, c.y + disc * .5f + m.space_l}, t.text, heading);
            sui::pop_font();
            const char *detail = title ? body.c_str() : line2;
            if (detail && *detail)
            {
                const float wrap = std::min(size.x - m.space_xl * 2, 520 * m.scale);
                ts = ImGui::CalcTextSize(detail, nullptr, false, wrap);
                d->AddText(ImGui::GetFont(), ImGui::GetFontSize(),
                           {c.x - std::min(ts.x, wrap) * .5f,
                            c.y + disc * .5f + m.space_l + ImGui::GetTextLineHeight() + m.space_s},
                           t.dim, detail, nullptr, wrap);
            }
        }
        if (!v.model && !welcome)
        {
            sui::push_font_small();
            const char *hint = "Drop .qc, .smd or .rmdl anywhere";
            const ImVec2 ts = ImGui::CalcTextSize(hint);
            const ImVec2 a(origin.x + m.space_m, origin.y + size.y - ts.y - m.space_s * 2 - m.space_m);
            d->AddRectFilled(a, {a.x + ts.x + m.space_m * 2, a.y + ts.y + m.space_s * 2}, sui::with_alpha(t.panel, .9f),
                             (ts.y + m.space_s * 2) * .5f);
            d->AddText({a.x + m.space_m, a.y + m.space_s}, t.faint, hint);
            sui::pop_font();
        }
    }
    sui::drop_overlay("Drop to open in ReMDL");
    ImGui::EndChild();
    RSR_TUT_TARGET_WINDOW("remdl.viewport");
    ImGui::EndChild();
}
void studio_log_dock(State &s, StudioPageUi &v, const V &actions, float height)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
    ImGui::BeginChild("log-dock", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    static const char *const tabs[] = {"Log", "CLI help"};
    sui::segmented("dock-tab", &v.dockTab, tabs, 2);
    if (v.dockTab == 0)
    {
        if (v.outcome != StudioOutcome::none || !v.jobs.empty())
        {
            ImGui::SameLine(0, m.space_m);
            if (!v.jobs.empty())
                sui::chip(v.running ? "Running" : "Waiting", sui::Tone::Accent, true);
            else if (v.outcome == StudioOutcome::succeeded)
                sui::chip("Succeeded", sui::Tone::Ok, true);
            else if (v.outcome == StudioOutcome::cancelled)
                sui::chip("Cancelled", sui::Tone::Warn, true);
            else
                sui::chip("Failed", sui::Tone::Err, true);
            RSR_TUT_TARGET("remdl.log.result");
        }
        char text[32];
        if (v.warnings > 0)
        {
            ImGui::SameLine(0, m.space_s);
            std::snprintf(text, sizeof text, v.warnings == 1 ? "%d warning" : "%d warnings", v.warnings);
            sui::chip(text, sui::Tone::Warn);
        }
    }
    const float right =
        m.icon_button * 4 + m.space_xs * 3 + ImGui::CalcTextSize("Follow").x + ImGui::GetFrameHeight() + m.space_m;
    ImGui::SameLine(0, m.space_m);
    if (ImGui::GetContentRegionAvail().x < right)
        ImGui::NewLine();
    else
        ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - right);
    ImGui::Checkbox("Follow", &v.followLog);
    (void)RSR_TUT_BOOL("remdl.log.follow", &v.followLog);
    ImGui::SameLine(0, m.space_s);
    if (sui::icon_button("copy", sui::Icon::Copy, "Copy output"))
    {
        std::scoped_lock lock(s.mutex);
        ImGui::SetClipboardText(s.log.c_str());
    }
    ImGui::SameLine(0, m.space_xs);
    if (sui::icon_button("save", sui::Icon::Download, "Save output"))
    {
        auto selected = pick(false, true);
        if (!selected.empty())
        {
            std::scoped_lock lock(s.mutex);
            write(path_utf8(selected), s.log);
        }
    }
    ImGui::SameLine(0, m.space_xs);
    if (sui::icon_button("clear", sui::Icon::Trash, "Clear log"))
    {
        std::scoped_lock lock(s.mutex);
        s.log.clear();
    }
    ImGui::SameLine(0, m.space_xs);
    if (sui::icon_button("close", sui::Icon::ChevronDown, "Hide log"))
        v.logDock = false;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, m.radius_m);
    if (v.dockTab == 0)
    {
        ImGui::BeginChild("log", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        sui::push_font_mono();
        {
            std::scoped_lock lock(s.mutex);
            const auto &log = s.log;
            const int lines = int(v.lineStarts.size());
            if (lines == 0 || log.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
                ImGui::TextUnformatted("No output yet");
                ImGui::PopStyleColor();
            }
            else
            {
                ImGuiListClipper clipper;
                clipper.Begin(lines);
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        const size_t b = std::min<size_t>(v.lineStarts[size_t(i)], log.size());
                        size_t e = i + 1 < lines ? v.lineStarts[size_t(i) + 1] : log.size();
                        e = std::max(b, std::min(e, log.size()));
                        while (e > b && (log[e - 1] == '\n' || log[e - 1] == '\r'))
                            --e;
                        const char *pb = log.data() + b;
                        const char *pe = log.data() + e;
                        const auto kind = studio_line({pb, size_t(pe - pb)});
                        const ImU32 color = kind == StudioLine::warning   ? t.warn
                                            : kind == StudioLine::failure ? t.err
                                                                          : t.text;
                        rsr::ui::log_entry_separator(i == 0);
                        ImGui::PushStyleColor(ImGuiCol_Text, color);
                        ImGui::TextUnformatted(pb, pe);
                        ImGui::PopStyleColor();
                    }
            }
            if (v.followLog && v.running &&
                ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - ImGui::GetTextLineHeight() * 3)
                ImGui::SetScrollHereY(1);
        }
        sui::pop_font();
        ImGui::EndChild();
    }
    else
    {
        ImGui::BeginChild("cli-help", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        if (v.reference.empty())
            v.reference = studio_ui_reference();
        float commandW = 220 * m.scale;
        for (const auto &entry : studioProfilesUi)
            commandW =
                std::max(commandW, ImGui::CalcTextSize(entry.label).x + ImGui::GetStyle().ScrollbarSize + m.space_m);
        const auto panes = sui::pane_sides(ImGui::GetCursorScreenPos(), ImGui::GetContentRegionAvail(),
                                           {"remdl.help.commands", commandW, sui::pane_list_least()}, {},
                                           sui::pane_form_least(), m.space_l);
        ImGui::BeginChild("commands", {panes.first, 0}, 0,
                          ImGuiWindowFlags_HorizontalScrollbar);
        if (ImGui::Selectable("CLI basics", v.referenceCommand == "CLI basics"))
            v.referenceCommand = "CLI basics";
        RSR_TUT_CONTROL("remdl.help.basics");
        for (const auto &entry : studioProfilesUi)
            if (std::string_view(entry.command) != "custom" &&
                ImGui::Selectable(entry.label, v.referenceCommand == entry.command))
                v.referenceCommand = entry.command;
        ImGui::EndChild();
        ImGui::SameLine(0, m.space_l);
        ImGui::BeginChild("entries", {0, 0});
        sui::search_field("##find", v.referenceFilter, int(sizeof v.referenceFilter), "Find an option", nullptr,
                          std::min(280 * m.scale, ImGui::GetContentRegionAvail().x));
        if (v.referenceBuilt != v.referenceCommand || v.referenceFilterBuilt != v.referenceFilter)
            studio_build_reference(v, actions);
        for (const auto &entry : v.referenceEntries)
        {
            if (!entry.title.empty())
            {
                sui::push_font_semibold();
                ImGui::TextUnformatted(entry.title.c_str());
                sui::pop_font();
            }
            ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
            ImGui::TextWrapped("%s", entry.text.c_str());
            ImGui::PopStyleColor();
            ImGui::Dummy({0, m.space_xs});
        }
        ImGui::EndChild();
        ImGui::EndChild();
    }
    RSR_TUT_TARGET_WINDOW("remdl.log");
    ImGui::EndChild();
}
// What the page's commands are doing, for the bars that show it.
std::string studio_run_text(const StudioPageUi &v)
{
    std::string text;
    for (const auto &run : v.jobs)
        if (run.started)
            text = run.label + "   " + std::to_string(int(studio_seconds_since(run.job->began))) + " s";
    if (text.empty() && !v.jobs.empty())
        text = v.jobs.front().label + " waits for another job";
    const int more = v.waiting - (v.running ? 0 : 1);
    if (more > 0)
        text += "   " + std::to_string(more) + " more waiting";
    return text;
}
void studio_summary_bar(StudioPageUi &v, float height)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_l, (height - ImGui::GetFrameHeight()) * .5f});
    ImGui::BeginChild("summary", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    sui::icon(sui::Icon::Log, t.dim);
    ImGui::SameLine(0, m.space_s);
    ImGui::AlignTextToFramePadding();
    char text[96];
    if (!v.jobs.empty())
    {
        ImGui::TextUnformatted(studio_run_text(v).c_str());
    }
    else if (v.outcome == StudioOutcome::none)
    {
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::TextUnformatted("No runs yet");
        ImGui::PopStyleColor();
    }
    else
    {
        ImGui::PushStyleColor(ImGuiCol_Text, v.outcome == StudioOutcome::failed ? t.err : t.text);
        ImGui::TextUnformatted(v.summary.c_str());
        ImGui::PopStyleColor();
        ImGui::SetItemTooltip("%s", v.summary.c_str());
        if (v.warnings > 0)
        {
            ImGui::SameLine(0, m.space_m);
            std::snprintf(text, sizeof text, v.warnings == 1 ? "%d warning" : "%d warnings", v.warnings);
            if (sui::chip(text, sui::Tone::Warn, false, "Show the log"))
            {
                v.logDock = true;
                v.dockTab = 0;
            }
        }
        ImGui::SameLine(0, m.space_m);
        std::snprintf(text, sizeof text, "%.1f s", v.lastSeconds);
        ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
        ImGui::TextUnformatted(text);
        ImGui::PopStyleColor();
    }
    const char *logLabel = v.logDock ? "Hide log" : "Show log";
    const float w = (v.lastOutput.empty() || !v.jobs.empty()
                         ? 0
                         : ImGui::CalcTextSize("Open output").x + ImGui::GetFontSize() * .7f + m.space_xs + m.space_l) +
                    ImGui::CalcTextSize(logLabel).x + ImGui::GetFontSize() * .7f + m.space_xs;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX() + m.space_m, ImGui::GetWindowContentRegionMax().x - w));
    if (!v.lastOutput.empty() && v.jobs.empty())
    {
        if (sui::link_button("Open output", sui::Icon::Folder))
            studio_open_output(v);
        ImGui::SameLine(0, m.space_l);
    }
    if (sui::link_button(logLabel, v.logDock ? sui::Icon::ChevronDown : sui::Icon::ChevronUp))
    {
        v.logDock = !v.logDock;
        v.dockTab = 0;
    }
    RSR_TUT_CONTROL("remdl.show_log");
    RSR_TUT_TARGET_WINDOW("remdl.summary");
    ImGui::EndChild();
}
#include "studio_event_timeline.inl"
void studio_field_row(State &s, StudioPageUi &v, const StudioProfileUi &profile, StudioFieldUi &u)
{
    const auto &m = sui::met();
    ImGui::PushID(u.key.c_str());
    const float x = ImGui::GetCursorPosX();
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, sui::tok().dim);
    ImGui::TextWrapped("%s", u.label.c_str());
    ImGui::PopStyleColor();
    if (ImGui::GetItemRectSize().x < ImGui::CalcTextSize("Output ").x + m.space_m)
        ImGui::SameLine(x + ImGui::CalcTextSize("Output ").x + m.space_m);
    ImGui::SetNextItemWidth(-FLT_MIN);
    auto &text = *u.text;
    if (u.boolean)
    {
        bool on = text == "true";
        if (ImGui::Checkbox("##value", &on))
            text = on ? "true" : "false";
    }
    else if (u.choice)
    {
        if (ImGui::BeginCombo("##value", text.empty() ? "Default" : text.c_str()))
        {
            if (ImGui::Selectable("Default", text.empty()))
                text.clear();
            for (auto &choice : (*u.field)["choices"].GetArray())
                if (ImGui::Selectable(choice.GetString(), text == choice.GetString()))
                    text = choice.GetString();
            ImGui::EndCombo();
        }
    }
    else
    {
        const float browse = u.file ? ImGui::GetFrameHeight() + m.space_xs : 0;
        ImGui::SetNextItemWidth(u.file ? -browse : -FLT_MIN);
        sui::push_font_mono();
        ImGui::InputTextWithHint("##value",
                                 u.key == "out"         ? "remdl-output"
                                 : u.key == "jobs"      ? "All cores"
                                 : u.label == "QC file" ? "Drop a .qc or browse"
                                 : u.key == "input"     ? "Drop a file or browse"
                                                        : "",
                                 &text);
        sui::pop_font();
    }
    RSR_TUT_TARGET_N("remdl.field.", u.key);
    if (!u.help.empty())
        tip(u.help.c_str());
    if (u.file)
    {
        ImGui::SameLine(0, m.space_xs);
        if (rsr::browse_icon(u.directory))
        {
            auto selected = pick(u.directory);
            if (!selected.empty())
            {
                text = selected;
                if (u.key == "input")
                {
                    studio_push_recent(s, v, text, profile.label);
                    if (studio_file_kind(text) == 0)
                        studio_workflow().openDocument = studio_source_path(s, text);
                }
            }
        }
    }
    if (u.key == "events" && !text.empty())
        studio_event_timeline(studio_source_path(s, text));
    ImGui::PopID();
}
void studio_refresh_command(State &s, StudioPageUi &v, const StudioProfileUi &p, const V &action)
{
    try
    {
        auto args = studio_ui_invocation(s, p, action, true);
        std::string line = "remdl", shown = "remdl";
        for (size_t i = 1; i < args.size(); ++i)
        {
            if ((args[i] == "--universal-cli" || args[i] == "--universal-working") && i + 1 < args.size())
            {
                ++i;
                continue;
            }
            const bool quote = args[i].find(' ') != std::string::npos;
            line += ' ';
            if (quote)
                line += '"';
            line += args[i];
            if (quote)
                line += '"';
            /* The visible line names files and folders; Copy gives the exact full command. */
            const auto path = path_utf8(args[i]);
            shown += ' ';
            if (args[i].size() > 2 && path.is_absolute() && path.has_filename())
            {
                auto name = path_text(path.filename());
                shown += name.find(' ') != std::string::npos ? '"' + name + '"' : name;
            }
            else
            {
                if (quote)
                    shown += '"';
                shown += args[i];
                if (quote)
                    shown += '"';
            }
        }
        v.commandLine = std::move(line);
        v.commandShown = std::move(shown);
        v.commandError.clear();
    }
    catch (const std::exception &e)
    {
        v.commandLine.clear();
        v.commandError = e.what();
    }
}
void studio_properties(State &s, StudioPageUi &v, const V &actions, const StudioProfileUi &p, const V &action,
                       ImVec2 size)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const std::string_view command = p.command;
    static const sui::PropTab tabs[] = {{sui::Icon::Cube, "Models"},      {sui::Icon::File, "QC"},
                                        {sui::Icon::Layers, "Physics"},   {sui::Icon::Info, "Inspect"},
                                        {sui::Icon::Sliders, "Advanced"}, {sui::Icon::Code, "Custom CLI"}};
    const int previousTab = v.tab;
    sui::properties_column_begin("props", tabs, 6, &v.tab, size);
    if (v.tab != previousTab && v.tab == 5)
        studio_select_profile(s, v, std::size(studioProfilesUi) - 1);
    sui::push_font_title();
    ImGui::TextUnformatted(studioTabNames[v.tab]);
    sui::pop_font();
    {
        std::string keys = ::rsr::keys::label("remdl.properties");
        if (!keys.empty())
        {
            ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(keys.c_str()).x);
            ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
            if (sui::link_button(keys.c_str()))
                v.props = false;
            ImGui::PopStyleColor();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Hide the properties");
        }
    }
    ImGui::SetCursorPosY(44 * m.scale);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {ImGui::GetStyle().ItemSpacing.x, 2 * m.scale});
    for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
    {
        const auto &candidate = studioProfilesUi[i];
        if (studio_tab_of(candidate) != v.tab)
            continue;
        const bool isCustom = std::string_view(candidate.command) == "custom";
        if (!isCustom && v.profileAction[i] < 0)
            continue;
        const bool selected = &candidate == &p;
        ImGui::PushID(int(i));
        if (studio_task_card("##card", studio_task_icon(candidate.command), candidate.label,
                             selected ? (std::string_view(candidate.command) == "compile"
                                             ? "Build from a QC, SMD or DMX file."
                                             : v.description.c_str())
                                      : nullptr,
                             selected))
            studio_select_profile(s, v, i);
        RSR_TUT_CONTROL_N("remdl.card.", candidate.command);
        if (!selected && v.profileAction[i] >= 0 && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", str(actions[unsigned(v.profileAction[i])], "description").c_str());
        ImGui::PopID();
    }
    ImGui::PopStyleVar();
    const bool taskInTab = studio_tab_of(p) == v.tab;
    if (!taskInTab)
    {
        ImGui::Dummy({0, m.space_s});
        ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
        ImGui::TextWrapped("Selected task: %s", v.custom ? "Custom CLI" : p.label);
        ImGui::PopStyleColor();
    }
    ImGui::Dummy({0, 14 * m.scale});
    /* Task section */
    sui::icon(studio_task_icon(p.command), t.dim);
    ImGui::SameLine(0, m.space_s);
    sui::push_font_title();
    ImGui::TextWrapped("%s", v.custom ? "Custom CLI" : p.label);
    RSR_TUT_TARGET("remdl.title");
    sui::pop_font();
    ImGui::Dummy({0, 6 * m.scale});
    const bool chooseOutputs = v.acceptsOutputs;
    if (!v.custom && v.target)
    {
        studio_segments(v, chooseOutputs);
        ImGui::Dummy({0, m.space_xs});
    }
    if (!v.custom)
        for (auto &u : v.fields)
            if (u.required)
                studio_field_row(s, v, p, u);
    const bool requiredTail = p.tail && command == "bodygroup-create";
    if (requiredTail && v.tail)
    {
        sui::prop_label(p.tail);
        studio_ui_local_control(*v.tail, "tail", "Required source files", false, true);
    }
    if (v.custom)
    {
        sui::prop_label("Arguments");
        studio_ui_local_control(*v.extra, "extra", "--help");
    }
    const bool optionalTail = p.tail && !requiredTail && command != "append";
    const int moreCount = (v.custom ? 0 : v.optional + 1) + 1 + (optionalTail ? 1 : 0) + (chooseOutputs ? 1 : 0);
    ImGui::PushID(p.command);
    if (v.testOpenMore)
        ImGui::GetStateStorage()->SetBool(ImGui::GetID("more"), true);
    if (auto &tutorial = studio_tutorial(); tutorial.more >= 0)
    {
        auto *storage = ImGui::GetStateStorage();
        const ImGuiID id = ImGui::GetID("more");
        if (std::none_of(tutorial.mores.begin(), tutorial.mores.end(), [&](const auto &more) { return more.id == id; }))
            tutorial.mores.push_back({storage, id, storage->GetBool(id, false)});
        storage->SetBool(id, tutorial.more == 1);
        tutorial.more = -1;
    }
    if (sui::more_options("more", moreCount))
    {
        ImGui::Indent(m.space_s);
        if (!v.custom)
            for (auto &u : v.fields)
                if (!u.required)
                    studio_field_row(s, v, p, u);
        if (optionalTail && v.tail)
        {
            sui::prop_label(p.tail);
            studio_ui_local_control(*v.tail, "tail", "Additional QC options");
        }
        if (!v.custom)
        {
            sui::prop_label("Extra CLI options");
            studio_ui_local_control(*v.extra, "extra", "Additional switches");
        }
        sui::prop_label("Working folder");
        studio_ui_local_control(*v.working, "working", "Input folder by default", true);
        if (chooseOutputs)
        {
            ImGui::Dummy({0, m.space_xs});
            studio_compile_source_controls(s, action);
        }
        ImGui::Unindent(m.space_s);
    }
    ImGui::PopID();
    ImGui::Dummy({0, m.space_s});
    std::string keys = ::rsr::keys::label("remdl.run");
    if (!v.jobs.empty() && sui::secondary_button("Cancel", sui::Icon::Stop, {-FLT_MIN, m.button_h * 1.2f}))
        studio_cancel(s, v);
    {
        char label[96];
        std::snprintf(label, sizeof label, "%s",
                      v.custom                                      ? "Run ReMDL"
                      : command == "compile" || command == "append" ? "Compile"
                                                                    : p.label);
        if (!keys.empty() && ImGui::CalcTextSize(label).x + ImGui::CalcTextSize(keys.c_str()).x + 72 * m.scale <
                                 ImGui::GetContentRegionAvail().x)
        {
            std::replace(keys.begin(), keys.end(), '+', ' ');
            std::snprintf(label + std::strlen(label), sizeof label - std::strlen(label), "    %s", keys.c_str());
        }
        if (sui::primary_button(label, sui::Icon::Play, {-FLT_MIN, 38 * m.scale}))
            studio_run(s, v, p, action);
        RSR_TUT_TARGET("remdl.run");
        if (!keys.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s  %s", v.custom ? "Run the command in Arguments" : "Run this task", keys.c_str());
    }
    ImGui::Dummy({0, m.space_xs});
    sui::push_font_small();
    if (sui::link_button(v.showCommand ? "Hide command" : "Show command", sui::Icon::Code))
    {
        v.showCommand = !v.showCommand;
        v.commandTime = -100;
    }
    RSR_TUT_CONTROL("remdl.show_command");
    ImGui::SameLine(0, 10 * m.scale);
    if (sui::link_button("QC source", sui::Icon::File))
        v.qcPanel = !v.qcPanel;
    RSR_TUT_CONTROL("remdl.qc_link");
    ImGui::SameLine(0, 10 * m.scale);
    const float helpW = ImGui::CalcTextSize("CLI help").x + ImGui::GetTextLineHeight() + m.space_s;
    if (ImGui::GetContentRegionAvail().x < helpW)
        ImGui::NewLine();
    else
        ImGui::SetCursorPosX(ImGui::GetWindowContentRegionMax().x - helpW);
    if (sui::link_button("CLI help", sui::Icon::Info))
    {
        v.logDock = !(v.logDock && v.dockTab == 1);
        v.dockTab = 1;
        v.referenceCommand = v.custom ? "CLI basics" : p.command;
    }
    sui::pop_font();
    if (v.showCommand)
    {
        const double now = ImGui::GetTime();
        if (now - v.commandTime > .25)
        {
            v.commandTime = now;
            studio_refresh_command(s, v, p, action);
        }
        ImGui::Dummy({0, m.space_xs});
        ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, m.space_s});
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, m.radius_m);
        ImGui::BeginChild("command", {0, 0}, ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar(2);
        ImGui::PopStyleColor();
        sui::push_font_mono();
        ImGui::PushStyleColor(ImGuiCol_Text, v.commandError.empty() ? t.text : t.faint);
        ImGui::PushTextWrapPos(ImGui::GetContentRegionMax().x - m.icon_button - m.space_s);
        ImGui::TextUnformatted(v.commandError.empty() ? v.commandShown.c_str() : v.commandError.c_str());
        if (v.commandError.empty() && ImGui::IsItemHovered())
            ImGui::SetTooltip("%s", v.commandLine.c_str());
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
        sui::pop_font();
        if (v.commandError.empty())
        {
            ImGui::SetCursorPos({ImGui::GetWindowContentRegionMax().x - m.icon_button, m.space_xs});
            if (sui::icon_button("copy-command", sui::Icon::Copy, "Copy command"))
                ImGui::SetClipboardText(v.commandLine.c_str());
        }
        RSR_TUT_TARGET_WINDOW("remdl.command_box");
        ImGui::EndChild();
    }
    if (!s.error.empty())
    {
        ImGui::Dummy({0, m.space_xs});
        sui::hint_box(s.error.c_str(), sui::Tone::Err, sui::Icon::Error);
    }
    if (!v.outputs.empty() || !v.lastOutput.empty())
    {
        ImGui::Dummy({0, m.space_s});
        const ImVec2 outputsStart = ImGui::GetCursorScreenPos();
        sui::section_title("Last output", int(v.outputs.size()));
        const float lh = ImGui::GetTextLineHeight();
        auto *d = ImGui::GetWindowDrawList();
        for (size_t i = 0; i < v.outputs.size(); ++i)
        {
            const auto &f = v.outputs[i];
            ImGui::PushID(int(i));
            const ImVec2 p0 = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            sui::push_font_mono();
            const ImVec2 ss = ImGui::CalcTextSize(f.size.c_str());
            sui::pop_font();
            const float nameW = std::max(lh, w - ss.x - lh - 2 * m.space_s);
            const float nameH = ImGui::CalcTextSize(f.name.c_str(), nullptr, false, nameW).y;
            const float h = std::max(m.row_h * .9f, nameH + m.space_s);
            if (ImGui::Selectable("##output", false, 0, {w, h}))
                studio_reveal(f.path);
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("Show %s in its folder", f.name.c_str());
            sui::draw_icon(d, f.icon, {p0.x + lh * .5f, p0.y + h * .5f}, lh * .8f, t.dim);
            d->AddText(ImGui::GetFont(), lh, {p0.x + lh + m.space_s, p0.y + (h - nameH) * .5f}, t.text, f.name.c_str(),
                       nullptr, nameW);
            sui::push_font_mono();
            d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p0.x + w - ss.x, p0.y + (h - ss.y) * .5f}, t.faint,
                       f.size.c_str());
            sui::pop_font();
            ImGui::PopID();
        }
        if (!v.lastOutput.empty() && sui::link_button("Open output folder", sui::Icon::Folder))
            studio_open_output(v);
        if (!v.lastOutput.empty())
            RSR_TUT_TARGET("remdl.open_output");
        RSR_TUT_TARGET_RECT("remdl.last_output", outputsStart,
                            ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                                   ImGui::GetCursorScreenPos().y));
    }
    studio_generated_controls(s);
    sui::properties_column_end();
}
void studio_status_bar(State &s, StudioPageUi &v, float height)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    const double now = ImGui::GetTime();
    auto &cli = studio_ui_local(s, "shared", "cli");
    if (now - v.cliChecked > 2)
    {
        v.cliChecked = now;
        std::error_code ec;
        v.cliKnown = fs::is_regular_file(
            cli.empty() ? rsr::renamed_output(root() / "modules/ReMDL/studio/bin/remdl.exe",
                                              root() / /*kRenamed*/ "modules/ReMDL/studio/bin/studiomdl.exe")
                        : path_utf8(cli),
            ec);
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.space_m, 0});
    ImGui::BeginChild("status", {0, height}, ImGuiChildFlags_AlwaysUseWindowPadding,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    sui::push_font_small();
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {m.space_xs, m.space_xs});
    const float lh = ImGui::GetTextLineHeight();
    ImGui::SetCursorPosY((height - lh) * .5f);
    const bool running = !v.jobs.empty();
    const bool failed = !running && v.outcome == StudioOutcome::failed;
    const char *message = running ? "Running" : failed ? "Last command failed" : "Ready";
    const auto tone = running ? sui::Tone::Accent : failed ? sui::Tone::Err : sui::Tone::Ok;
    const auto tint = sui::tone_color(tone);
    const auto pos = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(
        {pos.x - 6 * m.scale, pos.y - 4 * m.scale},
        {pos.x + ImGui::CalcTextSize(message).x + 20 * m.scale, pos.y + lh + 4 * m.scale}, sui::with_alpha(tint, .13f),
        10 * m.scale);
    sui::status_dot(tone);
    ImGui::SameLine(0, 6 * m.scale);
    ImGui::PushStyleColor(ImGuiCol_Text, tint);
    ImGui::TextUnformatted(message);
    ImGui::PopStyleColor();
    if (v.runs > 0)
    {
        ImGui::SameLine(0, m.space_l);
        ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
        ImGui::Text("Last run %.1f s", v.lastSeconds);
        ImGui::PopStyleColor();
    }
    const char *state = v.cliKnown ? "ReMDL CLI ready" : "ReMDL CLI missing";
    const char *path = cli.empty() ? "modules/ReMDL/studio/bin/remdl.exe" : cli.c_str();
    ImGui::SameLine(0, m.space_l);
    const float right = ImGui::GetWindowContentRegionMax().x;
    const float browse = ImGui::GetFrameHeight() + m.space_s;
    const float stateW = ImGui::CalcTextSize(state).x;
    const float room = ImGui::GetContentRegionAvail().x - browse;
    if (room > stateW)
    {
        const float pathW = std::min(ImGui::CalcTextSize(path).x, room - stateW - m.space_l);
        ImGui::SetCursorPosX(right - browse - stateW - std::max(0.f, pathW + m.space_l));
        ImGui::PushStyleColor(ImGuiCol_Text, v.cliKnown ? t.dim : t.warn);
        ImGui::TextUnformatted(state);
        ImGui::PopStyleColor();
        if (pathW > 0)
        {
            ImGui::SameLine(0, m.space_l);
            const auto a = ImGui::GetCursorScreenPos();
            ImGui::PushClipRect(a, {a.x + pathW, a.y + lh}, true);
            ImGui::PushStyleColor(ImGuiCol_Text, t.faint);
            ImGui::TextUnformatted(path);
            ImGui::PopStyleColor();
            ImGui::PopClipRect();
            ImGui::SetItemTooltip("%s", path);
        }
        ImGui::SameLine(0, m.space_s);
    }
    ImGui::SetCursorPos({right - ImGui::GetFrameHeight(), std::max(0.f, (height - ImGui::GetFrameHeight()) * .5f)});
    if (rsr::browse_icon(false, "studio-cli", "Choose ReMDL executable"))
    {
        auto selected = pick();
        if (!selected.empty())
        {
            cli = selected;
            v.cliChecked = -100;
        }
    }
    RSR_TUT_TARGET("remdl.status_browse");
    ImGui::PopStyleVar();
    sui::pop_font();
    RSR_TUT_TARGET_WINDOW("remdl.status");
    ImGui::EndChild();
}
void studio_handle_keys(State &s, StudioPageUi &v, const V &actions, const StudioProfileUi &p, const V &action)
{
    namespace k = ::rsr::keys;
    if (k::pressed("remdl.follow"))
        v.followLog = !v.followLog;
    if (k::pressed("remdl.copy_command"))
    {
        studio_refresh_command(s, v, p, action);
        if (!v.commandError.empty())
            s.error = v.commandError;
        else
            ImGui::SetClipboardText(v.commandLine.c_str());
    }
    if (k::pressed("remdl.run"))
        studio_run(s, v, p, action);
    if (k::pressed("remdl.cancel") && !ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        studio_cancel(s, v);
    if (k::pressed("remdl.qc_panel"))
        v.qcPanel = !v.qcPanel;
    if (k::pressed("remdl.properties"))
        v.props = !v.props;
    if (k::pressed("remdl.log"))
    {
        v.logDock = !v.logDock;
        v.dockTab = 0;
    }
    if (k::pressed("remdl.command"))
    {
        v.showCommand = !v.showCommand;
        v.commandTime = -100;
    }
    if (k::pressed("remdl.cli_help"))
    {
        v.logDock = true;
        v.dockTab = 1;
    }
    if (k::pressed("remdl.maximize"))
        v.maximized = !v.maximized;
    if (k::pressed("remdl.inspect"))
        v.inspect = v.inspect == 1 ? 0 : 1;
    if (k::pressed("remdl.frame") && v.scene)
        reset_scene_camera(v.scene);
    if (k::pressed("remdl.orbit"))
    {
        v.orbit = true;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::orbit);
    }
    if (k::pressed("remdl.fly"))
    {
        v.orbit = false;
        if (v.scene)
            set_scene_camera(v.scene, SceneCameraMode::free_roam);
    }
    if (k::pressed("remdl.open"))
        studio_open_dialog(s, v, actions);
    if (k::pressed("remdl.new_qc"))
        studio_new_qc(s, v);
    if (k::pressed("remdl.open_output"))
        studio_open_output(v);
    if (k::pressed("remdl.clear_log"))
    {
        std::scoped_lock lock(s.mutex);
        s.log.clear();
    }
    if (k::pressed("remdl.copy_log"))
    {
        std::scoped_lock lock(s.mutex);
        ImGui::SetClipboardText(s.log.c_str());
    }
    if (k::pressed("remdl.save_log"))
    {
        auto selected = pick(false, true);
        if (!selected.empty())
        {
            std::scoped_lock lock(s.mutex);
            write(path_utf8(selected), s.log);
        }
    }
    if (k::pressed("remdl.choose_cli"))
    {
        auto selected = pick();
        if (!selected.empty())
        {
            studio_ui_local(s, "shared", "cli") = selected;
            v.cliChecked = -100;
        }
    }
    if (k::pressed("remdl.appearance"))
        switch_module(s, sui::Module::Settings);
    for (size_t i = 0; i < v.taskKeys.size() && i < std::size(studioProfilesUi); ++i)
        if (k::pressed(v.taskKeys[i]))
            studio_select_profile(s, v, i);
}
void studio_qc_panel(State &s, StudioPageUi &v, const V &actions, const V &action, ImVec2 size)
{
    const auto &m = sui::met();
    const auto &t = sui::tok();
    if (!v.custom && v.input && studio_file_kind(*v.input) == 0)
    {
        studio_qc_pane(s, action, size);
        return;
    }
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.panel);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {m.pad, m.space_m});
    ImGui::BeginChild("qc-empty", size, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    if (sui::section_title("QC source", -1, sui::Icon::Close, "Hide the QC source panel"))
        v.qcPanel = false;
    ImGui::PushStyleColor(ImGuiCol_Text, t.dim);
    ImGui::TextWrapped("Open a QC file to edit it");
    ImGui::PopStyleColor();
    ImGui::Dummy({0, m.space_s});
    if (sui::secondary_button("Open QC file", sui::Icon::Folder))
    {
        auto selected = pick();
        if (!selected.empty())
            studio_open_path(s, v, actions, selected);
    }
    RSR_TUT_TARGET_WINDOW("remdl.qc");
    ImGui::EndChild();
}
std::string studio_tutorial_path(const std::string &relative)
{
    return relative.empty()
               ? relative
               : path_text(fs::absolute(::rsr::ui::tutorial::example(relative.c_str())).lexically_normal(), false);
}
// A box of the selected task; null when the task has none of that name.
std::string *studio_tutorial_field(State &s, StudioPageUi &v, const std::string &name)
{
    auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
    if (name == "tail" || name == "extra")
        return &studio_ui_local(s, v.custom ? "custom" : str(action, "id").c_str(), name.c_str());
    auto *field = v.custom ? nullptr : studio_ui_field(action, name.c_str());
    return field ? &value(s, *field) : nullptr;
}
void studio_tutorial_type(State &s, StudioPageUi &v, bool finish)
{
    auto &w = studio_tutorial();
    while (!w.typing.empty())
    {
        const auto &job = w.typing.front();
        const double now = ImGui::GetTime();
        if (w.typingStart < 0)
            w.typingStart = now;
        const size_t size = job.text.size(),
                     shown = finish ? size : std::min(size, size_t((now - w.typingStart) * double(size)) + 1);
        if (auto *text = studio_tutorial_field(s, v, job.key))
            *text = job.text.substr(0, shown);
        if (shown < size)
            return;
        w.typing.erase(w.typing.begin());
        w.typingStart = -1;
    }
}
void studio_tutorial_forget_documents()
{
    std::erase_if(studio_workflow().documents, [](const auto &entry) {
        return ::rsr::ui::tutorial::in_workspace(path_utf8(entry.second.path));
    });
}
void studio_tutorial_apply_view(StudioPageUi &v)
{
    if (!v.scene)
        return;
    set_scene_camera(v.scene, v.orbit ? SceneCameraMode::orbit : SceneCameraMode::free_roam);
    set_scene_orientation_helpers(v.scene, v.grid, v.axes);
    if (!v.sceneModel)
        return;
    set_scene_model_bones(v.scene, v.bones);
    set_scene_model_shading(v.scene, v.shading);
}
// Fields point into State::values, so they are dropped whenever entries go away and rebuilt by the next layout.
void studio_tutorial_drop_fields(StudioPageUi &v)
{
    v.fields.clear();
    v.outputFlags.clear();
    v.outputChoices.clear();
    v.targets.clear();
    v.input = v.target = v.extra = v.tail = v.working = nullptr;
    v.cacheAction = -1;
    v.commandTime = -100;
}
// First request of a tutorial run: keep the user's page, then start from an empty one.
void studio_tutorial_begin(State &s, StudioPageUi &v)
{
    auto &w = studio_tutorial();
    if (w.prepared)
        return;
    w.prepared = true;
    auto &flow = studio_workflow();
    std::map<std::string, std::string> values;
    for (const auto &[name, text] : s.values)
        if (name.starts_with("studio/"))
            values.emplace(name, text);
    ::rsr::ui::tutorial::on_exit(
        [&s, &v, &flow, &w, values = std::move(values), tool = s.tool, action = s.action, custom = v.custom, tab = v.tab,
         dockTab = v.dockTab, qcPanel = v.qcPanel, logDock = v.logDock, props = v.props, maximized = v.maximized,
         showCommand = v.showCommand, followLog = v.followLog,
         referenceCommand = v.referenceCommand, orbit = v.orbit, grid = v.grid, axes = v.axes, bones = v.bones,
         boneAxes = v.boneAxes, boneNames = v.boneNames, inspect = v.inspect, shading = v.shading,
         lastOutput = v.lastOutput, outputs = v.outputs, outputModel = v.outputModel, lastInput = v.lastInput,
         appended = flow.appended, generated = flow.generated, openDocument = flow.openDocument,
         rootDocument = flow.rootDocument, sourceError = flow.error] {
            const std::string cliKey = "studio/shared/@cli", recentKey = "studio/shared/@recent";
            const auto text = [](const auto &map, const std::string &name) {
                const auto at = map.find(name);
                return at == map.end() ? std::string() : at->second;
            };
            const auto cli = text(s.values, cliKey);
            const bool recentsChanged = text(s.values, recentKey) != text(values, recentKey);
            studio_tutorial_drop_fields(v);
            std::erase_if(s.values, [](const auto &entry) { return entry.first.starts_with("studio/"); });
            for (const auto &entry : values)
                s.values.insert(entry);
            if (!cli.empty())
                s.values[cliKey] = cli; // the user may have chosen the executable during the tutorial
            if (s.tool == tool)
                s.action = action;
            v.custom = custom;
            v.tab = tab;
            v.dockTab = dockTab;
            v.qcPanel = qcPanel;
            v.logDock = logDock;
            v.props = props;
            v.maximized = maximized;
            v.showCommand = showCommand;
            v.followLog = followLog;
            v.referenceCommand = referenceCommand;
            v.orbit = orbit;
            v.grid = grid;
            v.axes = axes;
            v.bones = bones;
            v.boneAxes = boneAxes;
            v.boneNames = boneNames;
            v.inspect = inspect;
            v.shading = shading;
            v.lastOutput = lastOutput;
            v.outputs = outputs;
            v.outputModel = outputModel;
            v.lastInput = lastInput;
            v.recentsLoaded = false;
            flow.appended = appended;
            flow.generated = generated;
            flow.openDocument = openDocument;
            flow.rootDocument = rootDocument;
            flow.error = sourceError;
            studio_tutorial_forget_documents();
            for (const auto &more : w.mores)
                more.storage->SetBool(more.id, more.open);
            w = {};
            try
            {
                studio_tutorial_apply_view(v);
            }
            catch (const std::exception &e)
            {
                s.error = e.what();
            }
            if (recentsChanged)
                shell_save(s);
        });
    studio_tutorial_drop_fields(v);
    std::erase_if(s.values, [](const auto &entry) {
        return entry.first.starts_with("studio/") && entry.first != "studio/shared/@recent" &&
               entry.first != "studio/shared/@cli";
    });
    v.lastOutput.clear();
    v.outputs.clear();
    v.outputModel.clear();
    flow.appended.clear();
    flow.generated.clear();
    flow.openDocument.clear();
    flow.rootDocument.clear();
    flow.error.clear();
    studio_tutorial_forget_documents();
}
bool studio_tutorial_user_edits()
{
    const auto &documents = studio_workflow().documents;
    return std::any_of(documents.begin(), documents.end(), [](const auto &entry) {
        return entry.second.dirty && !::rsr::ui::tutorial::in_workspace(path_utf8(entry.second.path));
    });
}
// "key=value;key=value", applied in order. Files are named relative to the tutorial workspace.
void studio_tutorial_prepare(State &s, StudioPageUi &v, const std::string &request)
{
    if (studio_tutorial_user_edits())
        return;
    studio_tutorial_begin(s, v);
    studio_tutorial_type(s, v, true);
    auto &w = studio_tutorial();
    auto &flow = studio_workflow();
    const auto set = [&](const std::string &name, const std::string &text) {
        if (auto *field = studio_tutorial_field(s, v, name))
            *field = text;
    };
    bool view = false;
    std::istringstream entries(request);
    for (std::string entry; std::getline(entries, entry, ';');)
    {
        const auto equals = entry.find('=');
        if (equals == std::string::npos)
            continue;
        const std::string name = entry.substr(0, equals), text = entry.substr(equals + 1);
        const bool on = text == "1";
        if (name == "task")
        {
            for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
                if (text == studioProfilesUi[i].command)
                    studio_select_profile(s, v, i);
        }
        else if (name == "tab")
            v.tab = std::atoi(text.c_str());
        else if (name == "input")
            set("input", studio_tutorial_path(text));
        else if (name == "input?")
        {
            if (auto *field = studio_tutorial_field(s, v, "input"); field && field->empty())
                *field = studio_tutorial_path(text);
        }
        else if (name == "out")
        {
            // A name that is taken gets the next free number, so a step can be run again.
            fs::path base = path_utf8(studio_tutorial_path(text)), path = base;
            std::error_code ec;
            for (unsigned n = 2; !text.empty() && fs::exists(path, ec); ++n)
            {
                path = base;
                path += L"-" + std::to_wstring(n);
            }
            set("out", text.empty() ? text : path_text(path, false));
        }
        else if (name == "out?")
        {
            // Runs of a tutorial stay in its workspace: a relative folder goes beside the input file.
            auto *field = studio_tutorial_field(s, v, "out");
            auto *input = studio_tutorial_field(s, v, "input");
            if (!field)
                continue;
            fs::path chosen = path_utf8(*field);
            if (!field->empty() && chosen.is_relative() && input && !input->empty())
                chosen = path_utf8(studio_source_path(s, *input)).parent_path() / chosen;
            chosen = chosen.lexically_normal();
            *field = !field->empty() && ::rsr::ui::tutorial::in_workspace(chosen) ? path_text(chosen, false)
                                                                                  : studio_tutorial_path(text);
        }
        else if (name == "outputs")
        {
            auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
            if (auto *target = v.custom ? nullptr : studio_ui_field(action, "target"))
                for (const auto &choice : studio_output_choices(*target))
                    studio_ui_local(s, "shared", studio_output_setting(choice.id).c_str()) =
                        choice.id == text ? "true" : "false";
        }
        else if (name == "append")
        {
            flow.error.clear();
            if (text.empty())
                flow.appended.clear();
            else
                studio_add_source(s, studio_tutorial_path(text));
        }
        else if (name == "made")
        {
            const auto colon = text.find(':');
            const std::string kind = text.substr(0, colon);
            if (colon != std::string::npos && std::none_of(flow.generated.begin(), flow.generated.end(),
                                                           [&](const auto &item) { return item.kind == kind; }))
                flow.generated.push_back({studio_tutorial_path(text.substr(colon + 1)), kind});
        }
        else if (name == "extra")
        {
            s.values[std::string("studio/") +
                     (v.custom ? "custom" : str(s.catalog["tools"][s.tool]["actions"][s.action], "id")) +
                     "/@initialized"] = "true";
            set("extra", text);
        }
        else if (name == "tail")
            set("tail", text);
        else if (name.starts_with("field."))
            set(name.substr(6), text);
        else if (name.starts_with("path."))
            set(name.substr(5), studio_tutorial_path(text));
        else if (name.starts_with("type."))
            w.typing.push_back({name.substr(5), text});
        else if (name == "qc")
            v.qcPanel = on;
        else if (name == "props")
            v.props = on;
        else if (name == "log")
            v.logDock = on;
        else if (name == "dock")
            v.dockTab = on ? 1 : 0;
        else if (name == "command")
            v.showCommand = on;
        else if (name == "maximized")
            v.maximized = on;
        else if (name == "more")
            w.more = on ? 1 : 0;
        else if (name == "orbit")
            v.orbit = on, view = true;
        else if (name == "grid")
            v.grid = on, view = true;
        else if (name == "axes")
            v.axes = on, view = true;
        else if (name == "bones")
            v.bones = on, view = true;
        else if (name == "shading")
            v.shading = SceneShading(std::atoi(text.c_str())), view = true;
        else if (name == "names")
            v.boneNames = on;
        else if (name == "inspect")
            v.inspect = on ? 1 : 0;
        else if (name == "bone")
            v.bone = std::atoi(text.c_str());
        else if (name == "play")
            v.playing = on;
        else if (name == "append_text")
        {
            auto *input = studio_tutorial_field(s, v, "input");
            if (!input || input->empty())
                continue;
            const auto path = studio_source_path(s, *input);
            if (!::rsr::ui::tutorial::in_workspace(path_utf8(path)))
                continue;
            auto &document = studio_qc_document(path);
            if (!document.loaded)
                continue;
            document.text += "\n" + text;
            document.dirty = document.text != document.saved;
            document.reloadEditor = true;
            ++document.revision;
        }
    }
    if (view)
        try
        {
            studio_tutorial_apply_view(v);
        }
        catch (const std::exception &e)
        {
            s.error = e.what();
        }
    v.cacheAction = -1; // rebuild the fields for the chosen task this frame
    v.commandTime = -100;
}
void studio_tutorial_states(State &s, StudioPageUi &v)
{
    // Text counts as entered once nothing is being typed or dragged any more, so 1 letter does not end a step.
    const auto idle = [&] { return studio_tutorial().typing.empty() && !ImGui::IsAnyItemActive(); };
    const auto filled = [&](const char *name) {
        const auto *text = ::rsr::ui::tutorial::g_live ? studio_tutorial_field(s, v, name) : nullptr;
        return text && !text->empty() && idle();
    };
    const auto task = [&](const char *command) {
        return !v.custom && str(s.catalog["tools"][s.tool]["actions"][s.action], "id") == command;
    };
    const auto edited = [&] {
        const auto *input = studio_tutorial_field(s, v, "input");
        if (!input || input->empty())
            return false;
        const auto at = studio_workflow().documents.find(lower(studio_source_path(s, *input)));
        return at != studio_workflow().documents.end() && at->second.dirty;
    };
    RSR_TUT_STATE("remdl.has_model", v.sceneModel && !v.pending.valid());
    RSR_TUT_STATE("remdl.sequence_on", v.clip != nullptr);
    RSR_TUT_STATE("remdl.qc_unsaved", edited());
    RSR_TUT_STATE("remdl.unsaved", studio_tutorial_user_edits());
    RSR_TUT_STATE("remdl.has_input", filled("input"));
    RSR_TUT_STATE("remdl.has_out", filled("out"));
    RSR_TUT_STATE("remdl.has_name", filled("input") && filled("name"));
    RSR_TUT_STATE("remdl.has_modelname", filled("modelname"));
    RSR_TUT_STATE("remdl.has_fps", filled("fps"));
    RSR_TUT_STATE("remdl.has_shape", filled("shape"));
    RSR_TUT_STATE("remdl.has_proxy", filled("collision-proxy"));
    RSR_TUT_STATE("remdl.has_packed", filled("input") && filled("packed") && filled("name"));
    RSR_TUT_STATE("remdl.has_rig", filled("input") && filled("rig"));
    RSR_TUT_STATE("remdl.has_tail", v.tail && !v.tail->empty() && idle());
    RSR_TUT_STATE("remdl.has_extra", filled("extra"));
    RSR_TUT_STATE("remdl.has_sources", !studio_workflow().appended.empty());
    RSR_TUT_STATE("remdl.has_filter", v.referenceFilter[0] && idle());
    RSR_TUT_STATE("remdl.qc_open", v.qcPanel);
    RSR_TUT_STATE("remdl.qc_closed", !v.qcPanel);
    RSR_TUT_STATE("remdl.qc_dirty", edited() && idle());
    RSR_TUT_STATE("remdl.qc_clean", !edited());
    RSR_TUT_STATE("remdl.log_open", v.logDock);
    RSR_TUT_STATE("remdl.help_open", v.logDock && v.dockTab == 1);
    RSR_TUT_STATE("remdl.command_shown", v.showCommand);
    RSR_TUT_STATE("remdl.props_hidden", !v.props);
    RSR_TUT_STATE("remdl.maximized", v.maximized);
    RSR_TUT_STATE("remdl.flying", !v.orbit);
    RSR_TUT_STATE("remdl.bones_shown", v.bones && v.sceneModel);
    RSR_TUT_STATE("remdl.bone_chosen", v.inspect == 1 && v.bone > 0);
    RSR_TUT_STATE("remdl.lod_other", v.lod > 0);
    RSR_TUT_STATE("remdl.skin_other", v.skin > 0);
    RSR_TUT_STATE("remdl.task_is.compile", task("compile"));
    RSR_TUT_STATE("remdl.task_is.compile-animation", task("compile-animation"));
    RSR_TUT_STATE("remdl.task_is.compile-rig", task("compile-rig"));
    RSR_TUT_STATE("remdl.task_is.custom", v.custom);
    RSR_TUT_STATE("remdl.task_is.qc", task("qc"));
}
void studio_tool_layout(State &s)
{
    auto &actions = s.catalog["tools"][s.tool]["actions"];
    if (actions.Empty())
    {
        ImGui::TextWrapped("ReMDL is unavailable: %s", str(s.catalog["tools"][s.tool], "error").c_str());
        return;
    }
    if (s.action < 0 || s.action >= int(actions.Size()))
        s.action = 0;
    if (const auto id = str(actions[s.action], "id"); id == "append")
    {
        for (unsigned i = 0; i < actions.Size(); ++i)
            if (str(actions[i], "id") == "compile")
            {
                select_action(s, i);
                break;
            }
    }
    studio_move_append_sources(s);
    /* Capture-only regression: exercise both form modes repeatedly before the screenshot. */
    if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0) &&
        rsr::env_setting_w(L"RSR_GUI_CAPTURE_STUDIO_ROUNDTRIP", nullptr, 0))
    {
        static unsigned frame = 0;
        ++frame;
        const char *requested = (frame == 8    ? "decompile-animation"
                                 : frame == 16 ? "compile"
                                 : frame == 24 ? "qc"
                                 : frame == 32 ? "compile"
                                               : nullptr);
        if (requested)
            for (unsigned i = 0; i < actions.Size(); ++i)
                if (str(actions[i], "id") == requested)
                {
                    select_action(s, i);
                    break;
                }
    }
    auto &v = studio_page();
    const auto recent = s.values.find("studio/shared/@recent");
    if (!v.recentsLoaded || (recent != s.values.end() && recent->second != v.recentSource))
        studio_load_recents(s, v);
    studio_register_keys(v);
    sui::palette::set_context("remdl");
    ::rsr::keys::set_scope("remdl", true);
    if (v.profileAction.size() != std::size(studioProfilesUi))
    {
        v.profileAction.assign(std::size(studioProfilesUi), -1);
        for (size_t i = 0; i < std::size(studioProfilesUi); ++i)
            for (unsigned a = 0; a < actions.Size(); ++a)
                if (str(actions[a], "id") == studioProfilesUi[i].command)
                    v.profileAction[i] = int(a);
    }
    /* Drops: the shared manifest already put the file into this task's input;
       switch task when the file kind needs another one. */
    {
        auto &rows = s.prepared[StudioPage];
        auto found = s.preparedSelection.find(StudioPage);
        const int selection = found == s.preparedSelection.end() ? -1 : found->second;
        if (v.seenPrepared == size_t(-1) && selection < 0)
        {
            v.seenPrepared = rows.size();
            v.seenSelection = selection;
        }
        else if (rows.size() != v.seenPrepared || selection != v.seenSelection)
        {
            v.seenPrepared = rows.size();
            v.seenSelection = selection;
            if (selection >= 0 && size_t(selection) < rows.size())
            {
                const auto path = rows[size_t(selection)].path;
                studio_open_path(s, v, actions, path);
            }
        }
    }
    if (const char *request = RSR_TUT_REQUEST("remdl.prepare"))
        studio_tutorial_prepare(s, v, request);
    if (::rsr::ui::tutorial::g_live)
        studio_tutorial_type(s, v, false);
    if (s.action != v.cacheAction && v.cacheAction >= 0 && !v.cacheCustom)
        v.custom = false;
    const StudioProfileUi *profile = &studioProfilesUi[0];
    {
        const auto id = str(actions[s.action], "id");
        for (const auto &candidate : studioProfilesUi)
            if (id == candidate.command)
                profile = &candidate;
    }
    if (v.custom)
        profile = &studio_custom_profile();
    auto &action = actions[s.action];
    if (s.action != v.cacheAction || v.custom != v.cacheCustom || s.values.size() < v.cacheValues)
    {
        studio_build_fields(s, v, *profile, action);
        v.cacheAction = s.action;
        v.cacheCustom = v.custom;
        v.commandTime = -100;
    }
    v.cacheValues = s.values.size();
    if (v.input && *v.input != v.lastInput)
    {
        v.lastInput = *v.input;
        v.outputModel.clear();
        v.outputs.clear();
    }
    const auto &p = *profile;
    studio_handle_keys(s, v, actions, p, action);
    studio_track_run(s, v);
    studio_index_log(s, v);
    studio_update_preview(s, v);
    studio_tutorial_states(s, v);

    const auto &m = sui::met();
    const auto &t = sui::tok();
    ImGui::PushID("remdl");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * m.scale, 6 * m.scale});
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {6 * m.scale, 6 * m.scale});
    ImGui::PushStyleColor(ImGuiCol_FrameBg, t.bg);
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    const ImVec2 before = ImGui::GetCursorPos();
    studio_header(s, v, actions, p, action);
    if (s.page != StudioPage)
    {
        ImGui::PopStyleColor(2);
        ImGui::PopStyleVar(2);
        ImGui::PopID();
        return;
    }
    ImGui::SetCursorPos({before.x, before.y + std::max(28 * m.scale, ImGui::GetFrameHeight() + 4 * m.scale)});
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const ImVec2 start = ImGui::GetCursorPos();
    const float statusH = std::round(std::max(26 * m.scale, ImGui::GetFontSize() + 8 * m.scale)),
                bodyH = std::max(160.f, avail.y - statusH), split = 6 * m.scale;
    const bool showQc = v.qcPanel && !v.maximized, showProps = v.props && !v.maximized;
    // Include the tab rail, panel padding and scrollbar in the splitter budget.
    const float chrome = m.tab_strip_w + 2 * m.pad + ImGui::GetStyle().ScrollbarSize;
    // The widest task label is measured once per font and size, not every frame.
    static const ImFont *labelFont = nullptr;
    static float labelSize = 0, labelWidest = 0;
    if (labelFont != ImGui::GetFont() || labelSize != ImGui::GetFontSize())
    {
        labelFont = ImGui::GetFont();
        labelSize = ImGui::GetFontSize();
        labelWidest = 0;
        for (const auto &task : studioProfilesUi)
            labelWidest = std::max(labelWidest, ImGui::CalcTextSize(task.label).x);
    }
    const float minProps =
        std::max(chrome + 300 * m.scale, chrome + labelWidest + 3 * m.space_m + ImGui::GetTextLineHeight());
    // Reserve room for playback controls even with both side panels open.
    const ImVec2 bodyAt = ImGui::GetCursorScreenPos();
    const auto panes = sui::pane_sides(
        bodyAt, {avail.x, bodyH}, {showQc ? "remdl.qc" : nullptr, 380 * m.scale, sui::pane_list_least()},
        {showProps ? "remdl.props" : nullptr, std::max(chrome + 308 * m.scale, avail.x * .205f), minProps},
        352 * m.scale, split);
    const float qcW = panes.first, propsW = panes.second, centreW = panes.rest;
    if (showQc)
        RSR_TUT_TARGET_RECT("remdl.splitter.qc", ImVec2(bodyAt.x + qcW, bodyAt.y),
                            ImVec2(bodyAt.x + qcW + split, bodyAt.y + bodyH));
    if (showProps)
        RSR_TUT_TARGET_RECT("remdl.splitter.props", ImVec2(bodyAt.x + avail.x - propsW - split, bodyAt.y),
                            ImVec2(bodyAt.x + avail.x - propsW, bodyAt.y + bodyH));
    if (showQc)
    {
        studio_qc_panel(s, v, actions, action, {qcW, bodyH});
        ImGui::SameLine(0, split);
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::PushStyleColor(ImGuiCol_ChildBg, t.bg);
    ImGui::BeginChild("centre", {centreW, bodyH}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    {
        const float summaryH = 40 * m.scale;
        const bool dock = v.logDock && !v.maximized;
        const ImVec2 centreAt = ImGui::GetCursorScreenPos();
        const float upperH = bodyH - summaryH;
        const float dockH = sui::pane_sides(centreAt, {centreW, upperH}, {},
                                            {dock ? "remdl.log" : nullptr, 210 * m.scale, 3 * m.row_h}, 5 * m.row_h,
                                            split, true)
                                .second;
        if (dock)
            RSR_TUT_TARGET_RECT("remdl.splitter.log", ImVec2(centreAt.x, centreAt.y + upperH - dockH - split),
                                ImVec2(centreAt.x + centreW, centreAt.y + upperH - dockH));
        const float viewportH = std::max(80.f, bodyH - summaryH - dockH - (dock ? split : 0));
        studio_viewport(s, v, actions, viewportH);
        float y = viewportH;
        if (dock)
        {
            y += split;
            ImGui::SetCursorPos({0, y});
            studio_log_dock(s, v, actions, dockH);
            y += dockH;
        }
        ImGui::SetCursorPos({0, y});
        studio_summary_bar(v, summaryH);
    }
    ImGui::EndChild();
    if (showProps)
    {
        ImGui::SameLine(0, split);
        RSR_TUT_TARGET_RECT("remdl.props", ImGui::GetCursorScreenPos(),
                            ImVec2(ImGui::GetCursorScreenPos().x + propsW, ImGui::GetCursorScreenPos().y + bodyH));
        studio_properties(s, v, actions, p, action, {propsW, bodyH});
    }
    ImGui::SetCursorPos({start.x, start.y + bodyH});
    studio_status_bar(s, v, statusH);
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
    ImGui::PopID();
}
/* Headless page render for `ui-kit-self-test out.png` with RSR_UI_KIT_PAGE=remdl:
   variant 0 welcome, 1 working state, 2 QC components with more options open. */
void studio_ui_test_page(int variant, int frame)
{
    auto &s = state();
    if (!s.loaded)
        load(s);
    s.page = StudioPage;
    s.tool = StudioPage;
    auto &v = studio_page();
    auto &actions = s.catalog["tools"][StudioPage]["actions"];
    if (frame == 0 && !actions.Empty())
    {
        v.custom = false;
        v.testOpenMore = variant == 2;
        for (unsigned i = 0; i < actions.Size(); ++i)
            if (str(actions[i], "id") == (variant == 2 ? "sequence-create" : "compile"))
            {
                select_action(s, i);
                break;
            }
        v.tab = variant == 2 ? 1 : 0;
        v.cacheAction = -1;
        const auto fixtures = root() / "modules/RePort/porting/converter_tests/fixtures/source49-authoring";
        if (variant == 1 && !fs::is_regular_file(fixtures / "baseline.qc"))
            throw Error("Studio UI fixture requires a developer checkout with converter_tests.");
        if (auto *field = studio_ui_field(actions[s.action], "input"))
            value(s, *field) = variant == 1 ? path_text(fixtures / "baseline.qc", false) : std::string();
        if (auto *field = studio_ui_field(actions[s.action], "out"))
            value(s, *field) = variant == 1 ? path_text(fixtures / "out", false) : std::string();
        v.qcPanel = v.logDock = v.showCommand = variant == 1;
        v.dockTab = 0;
        v.recentsLoaded = true;
        v.recents.clear();
        for (const char *name : {"baseline.qc", "controller.qc", "hierarchy.qc"})
            v.recents.push_back({path_text(fixtures / name, false), name, "Compile model"});
        {
            std::scoped_lock lock(s.mutex);
            s.log = variant == 1 ? "remdl compile baseline.qc --target apex-s3 --outputs rmdl,rrig\n"
                                   "Reading baseline_ref.smd   1 204 triangles\n"
                                   "Building RRIG   12 bones\n"
                                   "Warning: bone jx_c_pov has no weights\n"
                                   "Wrote out/baseline.rmdl   212 KB\n"
                                   "Wrote out/baseline.rrig   18 KB\n"
                                   "Done in 3.1 s\n"
                                 : "";
        }
        v.lineStarts.clear();
        v.indexed = 0;
        v.runLogStart = 0;
        v.warnings = 0;
        if (variant == 1)
        {
            v.runs = 1;
            v.outcome = StudioOutcome::succeeded;
            v.lastSeconds = 3.1;
            v.runTask = "Compile model";
            v.summary = "Compiled baseline.rmdl";
            v.lastOutput = path_text(fixtures / "out", false);
            v.outputs = {{"baseline.rmdl", "", "212 KB", sui::Icon::Cube},
                         {"baseline.rrig", "", "18 KB", sui::Icon::Graph}};
            v.lastInput = path_text(fixtures / "baseline.qc", false);
        }
        else
        {
            v.runs = 0;
            v.outcome = StudioOutcome::none;
            v.outputs.clear();
            v.lastOutput.clear();
        }
    }
    static double total = 0, worst = 0;
    const auto begin = std::chrono::steady_clock::now();
    studio_tool_layout(s);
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
        std::fprintf(stderr, "remdl page variant %d: %.3f ms average, %.3f ms worst (frames 4 to 11)\n", variant,
                     total / 8, worst);
}
const bool studioTestPageRegistered = (sui::register_test_page("remdl", &studio_ui_test_page), true);
/* --ui-capture ReMDL: RUT_CAPTURE_OPEN files or folders enter the shared drop path (staged, the first or the
   RUT_CAPTURE_SELECT match selected, then studio_open_path picks the task and loads the preview). */
void studio_capture_open(State &s)
{
    auto paths = capture_open_paths();
    if (paths.empty())
        return;
    for (auto &path : paths)
        s.dropped[StudioPage].push_back(path);
    capture_select() = capture_select_env();
    studio_page().captureWait = true;
    // RUT_CAPTURE_SHADING=textured previews with the model's materials.
    if (wchar_t shading[16]{}; rsr::env_setting_w(L"RUT_CAPTURE_SHADING", shading, 16) &&
                                std::wstring_view(shading) == L"textured")
        studio_page().shading = SceneShading::Textured;
}
/* True until the capture input was staged, opened, and its model preview is bound to the scene (or failed). */
bool studio_capture_loading(const State &s)
{
    auto &v = studio_page();
    if (!v.captureWait || s.page != StudioPage)
        return false;
    const auto queued = s.dropped.find(StudioPage);
    const auto staged = s.prepared.find(StudioPage);
    if ((queued != s.dropped.end() && !queued->second.empty()) || staged == s.prepared.end() ||
        v.seenPrepared != staged->second.size() || v.cacheAction < 0 || v.pending.valid())
        return true; // cacheAction < 0: the opened task's fields (v.input) are rebuilt next frame
    const bool failed = !v.modelError.empty() || !s.error.empty() || v.sceneFailed;
    const bool shown =
        v.input && (!studio_previewable(*v.input) || (v.model && (v.sceneModel || !studio_device())));
    if (failed || shown)
        v.captureWait = false;
    return v.captureWait;
}
