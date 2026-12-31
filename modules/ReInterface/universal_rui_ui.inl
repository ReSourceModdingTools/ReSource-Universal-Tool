// Media Foundation writes the live stage's video captures. System headers belong at global scope, and this file is
// included inside rsr::universal_internal.
} // namespace universal_internal
} // namespace rsr
#include <mfapi.h>
#include "foundation/runtime_settings.hpp"
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <codecapi.h>
#pragma comment(lib, "mfplat.lib")
#pragma comment(lib, "mfreadwrite.lib")
#pragma comment(lib, "mfuuid.lib")
namespace rsr
{
namespace universal_internal
{
#include "universal_rui_help.inl"
#include "universal_rui_motion.inl"
// Original modules/ReInterface/rui/main.py workflow, rendered natively. The backend owns
// project validation, argument substitution, anchors and canonical preview bounds.
#include "universal_rui_components_ui.inl"
#include "universal_rui_image_export_ui.inl"

bool is_rui_image_file(const std::string &extension)
{
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" || extension == ".bmp" ||
           extension == ".tga" || extension == ".dds" || extension == ".tif" || extension == ".tiff";
}

struct RuiImageLayer
{
    GpuTexture texture;
    std::string error;
};

RuiImageLayer load_rui_image(ID3D11Device *device, const fs::path &path)
{
    RuiImageLayer result;
    try
    {
        if (!device)
            throw Error("The graphics card cannot be used for the preview.");
        auto images = load_atlas_images({path});
        if (images.size() != 1)
            throw Error("This is not a flat picture. Choose another one.");
        const auto &image = images.front();
        result.texture = upload_dds(device, atlas_dds(image.width, image.height, image.rgba, false));
    }
    catch (const std::exception &error)
    {
        result.error = error.what();
    }
    return result;
}

#include "universal_rui_native_image_editor.inl"

fs::path rui_decompile_folder()
{
    const auto parent = fs::temp_directory_path() / "ReSource" / "RUI";
    fs::create_directories(parent);
    GUID id{};
    wchar_t name[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, name, static_cast<int>(std::size(name))))
        throw Error("Could not allocate a temporary RUI folder.");
    const auto folder = parent / name;
    if (!fs::create_directory(folder))
        throw Error("Could not create a new RUI decompile folder.");
    return folder;
}

fs::path save_rui_decompile(const J &project, const std::string &path, const fs::path &parent,
                            const NativeRuiImageEditor &imageEditor)
{
    auto name = str(project, "name");
    std::replace_if(
        name.begin(), name.end(),
        [](unsigned char ch) {
            return !((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '_' ||
                     ch == '-');
        },
        '_');
    const auto stem = std::string("RUI") + (name.empty() ? "" : "-" + name.substr(0, 100));
    auto folder = parent / path_utf8(stem);
    for (unsigned suffix = 2; !fs::create_directory(folder); ++suffix)
        folder = parent / path_utf8(stem + "-" + std::to_string(suffix));
    // A project that could not be saved whole leaves nothing behind.
    const auto undo = [](const fs::path *made) {
        std::error_code error;
        fs::remove_all(*made, error);
    };
    std::unique_ptr<const fs::path, decltype(undo)> created(&folder, undo);

    const auto &sections = project["sections"];
    for (auto section = sections.MemberBegin(); section != sections.MemberEnd(); ++section)
    {
        auto source = open_rui_section(path, section->value);
        const auto leaf = path_utf8(str(section->value, "file"));
        std::ofstream output(folder / leaf, std::ios::binary);
        if (!output)
            throw Error("Could not save an RUI section.");
        // Zero-byte sections are valid.
        if (source.peek() != std::char_traits<char>::eof())
            output << source.rdbuf();
        if (!output)
            throw Error("Could not write an RUI section.");
    }
    J saved;
    saved.CopyFrom(project, saved.GetAllocator());
    auto images = imageEditor.serialize(folder);
    auto &alloc = saved.GetAllocator();
    if (saved.HasMember("image_layers"))
        saved["image_layers"].CopyFrom(images, alloc);
    else if (!images.Empty())
        saved.AddMember("image_layers", V(images, alloc), alloc);
    auto imageArguments = imageEditor.argumentObject();
    if (saved.HasMember("image_arguments"))
        saved.RemoveMember("image_arguments");
    if (!imageArguments.ObjectEmpty())
        saved.AddMember("image_arguments", V(imageArguments, alloc), alloc);
    pack_rui_own_pictures(saved, path_utf8(path).parent_path(), folder);
    write(folder / "control.json", json(saved));
    (void)created.release();
    return folder;
}

constexpr const char *kRuiUntitledProject =
    R"({"format":"s3-rui-preview","version":1,"name":"Untitled",)"
    R"("width":1920,"height":1080,"background":"#121921","arguments":[],"layers":[]})";

// --ui-capture only (shared contract): RUT_CAPTURE_OPEN lists RPAKs, JSON projects or RSX layout exports that open
// through the normal Browse RPAK Widgets / drop paths; RUT_CAPTURE_SELECT picks the first widget whose name or GUID
// contains the text (case-insensitive), otherwise the first widget of the package.
void rui_capture_sample(State &s)
{
    const auto env = [](const wchar_t *name) {
        std::array<wchar_t, 32768> text{};
        const auto n = GetEnvironmentVariableW(name, text.data(), DWORD(text.size()));
        return n && n < text.size() ? path_text(fs::path(std::wstring(text.data(), n)), false) : std::string();
    };
    const auto open = env(L"RUT_CAPTURE_OPEN");
    if (open.empty())
        return;
    s.values["rui/native/@capture-open"] = open;
    s.values["rui/native/@capture-select"] = lower(env(L"RUT_CAPTURE_SELECT"));
}

// ---------------------------------------------------------------- live stage
// Plays game RUIs the way the engine does: every RUI keeps one simulated instance whose callback runs once per
// frame (rui_live_eval), and all of them draw into one target in engine order.
using RuiStageValue = std::variant<bool, long long, double, std::vector<double>, std::string>;

struct RuiStageArgument
{
    unsigned offset = 0;
    int kind = 0;
    std::string name, type;
    RuiStageValue initial, value;
    bool declared = false; // the project file sets it, so it is always sent
    // What the evaluator uses while nothing sets the argument, so the RUI shows (rui_preview_inputs.py).
    std::optional<RuiStageValue> preview;
    std::string source;   // script file the preview value comes from
    bool assumed = false; // `value` is the preview value
    bool touched = false; // set by the user, so it is sent even when it equals the stored default
    bool hides = false;   // its stored default hides the RUI
};

struct RuiStageTrigger
{
    int id = 0;
    double time = 0.;
    std::string label;
    std::map<unsigned, RuiStageValue> values;
};

struct RuiStageItem
{
    int id = 0;
    std::string name, path, error;
    J project;
    std::shared_ptr<const J> base; // project with the evaluator's current report
    std::vector<RuiStageArgument> arguments;
    std::vector<RuiStageTrigger> triggers;
    std::map<std::string, std::map<unsigned, RuiStageValue>> states;
    std::shared_ptr<native_rui_preview::PreviewTree> tree;
    native_rui_preview::PackageSnapshot packages;
    NativeRuiPreview preview;
    std::map<long long, std::shared_ptr<const J>> frames;
    bool visible = true, changed = true, fresh = false, running = false, approximate = false, replayed = true,
         hidden = false; // the RUI's callback hid it in the frame on screen
    bool remeasure = false; // evaluate again with the sizes in `measures`
    native_rui_preview::MeasureFeedback measures;
    RuiPreviewInputs inputs; // files chosen in Edit for movies, nested RUIs and render targets
    unsigned filesRevision = 0; // grows when `inputs` change
    std::shared_ptr<const J> live; // state read from the running game; it replaces the simulated frame
    unsigned liveUpdates = 0;
    int liveInstances = 0;
    std::string livePhase, liveNote; // why the game supplies nothing yet
    bool follows = false;    // leaves the stage when another RUI is opened
    bool opened = false;     // the first report arrived and the playhead was placed
    bool draws = true;       // some values make it show
    double showsAt = 0.;     // timeline time that shows the most
    unsigned revision = 0, composing = 0; // evaluation counter, and its value for the frame being composed
    int request = 0;
    long long asked = -1; // last frame index asked for
    ImVec2 offset{};      // editor arrangement, as a fraction of the stage
    float scale = 1.f;
};

const char *rui_kind_name(int kind)
{
    constexpr const char *names[] = {"None",      "String",    "Asset",    "Bool",  "Int",       "Float",
                                     "Float2",    "Float3",    "Color",    "Game time", "Wall time", "UI handle",
                                     "Image",     "Font face", "Font hash", "Array"};
    return kind >= 0 && kind < int(std::size(names)) ? names[kind] : "Unknown";
}

// Storage each argument kind has in the instance; kinds a script cannot set directly have none.
std::optional<RuiStageValue> rui_stage_value(int kind, const V *from)
{
    const auto number = [](const V *value) { return value && value->IsNumber() ? value->GetDouble() : 0.; };
    switch (kind)
    {
    case 1:
    case 2:
    case 12:
    case 13:
        return RuiStageValue(from && from->IsString() ? std::string(from->GetString()) : std::string());
    case 3:
        return RuiStageValue(from && (from->IsBool() ? from->GetBool() : number(from) != 0.));
    case 4:
    case 10:
    case 14:
        return RuiStageValue(static_cast<long long>(number(from)));
    case 5:
    case 9:
        return RuiStageValue(number(from));
    case 6:
    case 7:
    case 8:
    {
        std::vector<double> channels(static_cast<std::size_t>(kind - 4), 0.);
        if (from && from->IsArray())
            for (unsigned i = 0; i < from->Size() && i < channels.size(); ++i)
                channels[i] = number(&(*from)[i]);
        return RuiStageValue(std::move(channels));
    }
    default:
        return std::nullopt;
    }
}

V rui_stage_json(const RuiStageValue &value, J::AllocatorType &alloc)
{
    return std::visit(
        [&](const auto &typed) {
            using T = std::decay_t<decltype(typed)>;
            V out;
            if constexpr (std::is_same_v<T, bool>)
                out.SetBool(typed);
            else if constexpr (std::is_same_v<T, long long>)
                out.SetInt64(typed);
            else if constexpr (std::is_same_v<T, double>)
                out.SetDouble(typed);
            else if constexpr (std::is_same_v<T, std::string>)
                out.SetString(typed.c_str(), alloc);
            else
            {
                out.SetArray();
                for (const double channel : typed)
                    out.PushBack(channel, alloc);
            }
            return out;
        },
        value);
}

// Position of the RUI's draw group in the engine's frame: S3 draws groups 4, 2, 3, 8, 5, 6, 1, 7.
// Script names 2 to 7: world, view model, none for 4, cockpit, HUD, post effects. Group 4 holds panels
// built into static props; planes and spheres draw with the world. TF|2 has fewer groups in the same relative order.
int rui_draw_group(const V *placement)
{
    static constexpr std::array order{4, 2, 3, 8, 5, 6, 1, 7};
    const auto position = [](int group) { return int(std::find(order.begin(), order.end(), group) - order.begin()); };
    if (!placement || !placement->IsObject())
        return position(6);
    const auto mode = str(*placement, "mode");
    if (mode == "static_prop")
        return position(4);
    if (mode == "plane" || mode == "sphere")
        return position(2);
    const auto group = str(*placement, "draw_group");
    return position(group == "RUI_DRAW_WORLD"         ? 2
                    : group == "RUI_DRAW_VIEW_MODEL"  ? 3
                    : group == "RUI_DRAW_COCKPIT"     ? 5
                    : group == "RUI_DRAW_POSTEFFECTS" ? 7
                                                      : 6);
}

native_rui_preview::Projection rui_stage_projection(const V *placement)
{
    const RuiPlacementPreview initial;
    native_rui_preview::Projection out{initial.origin,     initial.right,        initial.down,       false,
                                       initial.planeClip,  initial.depthPreview, initial.horizontal, initial.vertical,
                                       initial.radius,     initial.depthCut};
    if (!placement || !placement->IsObject())
        return out;
    const auto vector = [&](const char *key, std::array<float, 3> &to) {
        if (const auto *value = native_rui_preview::field(*placement, key); value && value->IsArray())
            for (unsigned i = 0; i < 3 && i < value->Size(); ++i)
                if ((*value)[i].IsNumber())
                    to[i] = (*value)[i].GetFloat();
    };
    const auto number = [&](const char *key, float &to) {
        if (const auto *value = native_rui_preview::field(*placement, key); value && value->IsNumber())
            to = value->GetFloat();
    };
    const auto flag = [&](const char *key, bool &to) {
        if (const auto *value = native_rui_preview::field(*placement, key); value && value->IsBool())
            to = value->GetBool();
    };
    vector("origin", out.origin);
    vector("right", out.right);
    vector("down", out.down);
    out.curved = str(*placement, "mode") == "sphere";
    flag("clip", out.planeClip);
    flag("preview_depth", out.depthPreview);
    number("horizontal_arc", out.horizontal);
    number("vertical_arc", out.vertical);
    number("radius", out.radius);
    number("preview_depth_cut", out.depthCut);
    return out;
}

struct RuiStage
{
    using Vec3 = std::array<float, 3>;
    struct Part
    {
        int id;
        std::string path;
        std::shared_ptr<const J> base, frame;
        std::shared_ptr<native_rui_preview::PreviewTree> tree;
        std::shared_ptr<native_rui_preview::CompositePipeline> pipeline;
        native_rui_preview::PackageSnapshot packages;
        RuiPreviewInputs inputs;
    };
    struct Composed
    {
        long long frame = -1;
        std::vector<std::tuple<int, NativeRuiPreview, bool>> previews; // item, preview, hidden
    };

    std::vector<std::unique_ptr<RuiStageItem>> items;
    native_rui_preview::Playback play;
    native_rui_preview::StageTarget target; // the stage at its own size, for captures
    native_rui_preview::StageTarget screen; // the visible part at screen resolution, so every zoom is sharp
    native_rui_preview::StageTarget probe;  // the stage without its background, to measure what the RUIs draw
    std::unique_ptr<native_rui_preview::StagePresenter> presenter;
    std::future<Composed> composing;
    std::vector<std::pair<int, const J *>> composedKey, wantedKey;
    long long composedFrame = -1;
    unsigned long long serial = 0; // grows whenever a composed frame replaces the one on screen
    std::string drawn, screenDrawn, status;
    int selected = -1, nextId = 0;
    double clock = 10.; // game time at 0 s on the timeline; positive so argument times before the start stay valid
    bool fromPlayhead = false;
    std::string stateName;
    std::string tutorialTab; // a tutorial asks for this side tab once

    int view = 0; // 0 Screen, 1 Layers, 2 World
    int width = 0, height = 0; // 0 follows the largest RUI
    float zoom = 0.f;          // 0 frames the RUI, or the whole stage
    ImVec2 pan{};
    bool wholeStage = false;
    native_rui_preview::ContentBounds content; // everything drawn since the framing was last reset
    std::string contentKey, measuredKey, measuredValues;
    // What the frame on screen was made from, and the one being composed: values, then files.
    std::pair<std::string, std::string> composedFrom, wantedFrom;
    unsigned arrivals = 0; // times a picture finished loading after its RUI
    std::set<long long> measuredFrames; // frames `content` already includes
    long long measuringFrame = -1;
    RuiSidePanels sides;
    std::string followedPath;
    std::array<int, 2> typedSize{}; // stage size while it is being typed
    bool typingSize = false;
    ImVec2 frameLow{}, frameHigh{}; // eased framing, in stage 0..1 space; empty until the first frame
    float yaw = 35.f, pitch = 25.f, itemGap = .25f, layerGap = .04f;

    int background = 0; // 0 none, 1 colour, 2 image
    std::array<float, 3> colour{.05f, .055f, .06f};
    RuiImageLayer backdrop, reference;
    std::string backdropPath, referencePath;
    bool compare = false;
    int compareMode = 0; // 0 Overlay, 1 Wipe, 2 Blink, 3 Difference
    float opacity = .5f, wipe = .5f, gain = 1.f, referenceScale = 1.f;
    ImVec2 referenceOffset{};

    std::unique_ptr<native_rui_preview::CaptureWriter> capture;
    std::future<std::string> still;
    // The game that feeds the stage, and what it shows for each RUI.
    rsr::game::Session liveGame;
    rsr::game::Session::Status liveStatus;
    rsr::game::LiveSettings liveSettings;
    RuiLiveFeed liveFeed;
    bool liveSettingsRead = false;
    int liveInstance = 0;
    double connectedFrom = 0., receivedFrom = 0.;
    std::string liveError, mapFilter, mapError;
    std::vector<rsr::game::InstalledMap> maps;
    std::future<std::pair<std::vector<rsr::game::InstalledMap>, std::string>> mapSearch;
    fs::path mapRoot, mapMods;

    int captureFormat = 0, captureQuality = 100;
    long long captureFrame = 0;
    double captureFrom = 0., captureTo = 0.;
    bool captureRange = false;
    double captureReturn = 0.;

    static const V *placement(const RuiStageItem &item)
    {
        return native_rui_preview::field(item.project, "script_placement");
    }

    RuiStageItem *current()
    {
        for (auto &item : items)
            if (item->id == selected)
                return item.get();
        return nullptr;
    }

    void add(const J &source, const std::string &path, native_rui_preview::PackageSnapshot packages,
             ID3D11Device *device, const std::string &python)
    {
        auto item = std::make_unique<RuiStageItem>();
        item->id = nextId++;
        item->path = path;
        item->packages = std::move(packages);
        item->tree = std::make_shared<native_rui_preview::PreviewTree>(item->packages, device, python);
        item->project.CopyFrom(source, item->project.GetAllocator());
        item->name = path_text(path_utf8(str(source, "name")).filename());
        if (item->name.empty())
            item->name = path_text(path_utf8(path).parent_path().filename());
        if (const auto *rows = native_rui_preview::field(source, "argument_descriptors"); rows && rows->IsArray())
            for (const auto &row : rows->GetArray())
            {
                const auto *kind = native_rui_preview::field(row, "kind"),
                           *offset = native_rui_preview::field(row, "offset");
                if (!kind || !kind->IsInt() || !offset || !offset->IsUint())
                    continue;
                auto value = rui_stage_value(kind->GetInt(), native_rui_preview::field(row, "default"));
                if (!value)
                    continue;
                RuiStageArgument argument;
                argument.offset = offset->GetUint();
                argument.kind = kind->GetInt();
                argument.type = rui_kind_name(argument.kind);
                argument.name = str(row, "name");
                if (argument.name.empty())
                    argument.name = argument.type + " at " + std::to_string(argument.offset);
                argument.initial = argument.value = std::move(*value);
                const auto key = std::to_string(argument.offset);
                // Unsaved edits of the open RUI and arguments stored in the project count as script sets.
                for (const auto *source_ : {"preview_arguments", "default_edits", "image_defaults"})
                    if (const auto *edits = native_rui_preview::field(source, source_))
                        for (const auto &name : {key, argument.name})
                            if (const auto *edit = native_rui_preview::field(*edits, name.c_str()))
                            {
                                argument.value = *rui_stage_value(argument.kind, edit);
                                argument.declared = true;
                            }
                item->arguments.push_back(std::move(argument));
            }
        for (const auto *key : {"preview_arguments", "default_edits", "image_defaults"})
            item->project.RemoveMember(key);
        rebase(*item, nullptr);
        selected = item->id;
        items.push_back(std::move(item));
    }

    static void rebase(RuiStageItem &item, const V *report)
    {
        auto next = std::make_shared<J>();
        next->CopyFrom(item.project, next->GetAllocator());
        if (report)
        {
            next->RemoveMember("preview_bindings");
            V copy(*report, next->GetAllocator());
            next->AddMember("preview_bindings", std::move(copy), next->GetAllocator());
        }
        item.base = std::move(next);
    }

    // Names and preview values the evaluator found for this RUI's arguments.
    void learn(RuiStageItem &item, const V &report)
    {
        using native_rui_preview::field;
        const auto *names = field(report, "argument_names"), *values = field(report, "preview_values"),
                   *hiding = field(report, "hidden_by");
        for (auto &argument : item.arguments)
        {
            const auto key = std::to_string(argument.offset);
            if (names)
                if (const auto name = str(*names, key.c_str()); !name.empty())
                    argument.name = name;
            argument.preview.reset();
            argument.source.clear();
            if (const auto *row = values ? field(*values, key.c_str()) : nullptr)
            {
                argument.preview = rui_stage_value(argument.kind, field(*row, "value"));
                argument.source = str(*row, "source");
            }
            argument.hides = false;
            if (hiding && hiding->IsArray())
                for (const auto &offset : hiding->GetArray())
                    argument.hides |= offset.IsUint() && offset.GetUint() == argument.offset;
            if (argument.assumed || (!argument.declared && !argument.touched && argument.value == argument.initial))
            {
                argument.assumed = argument.preview.has_value();
                argument.value = argument.preview.value_or(argument.initial);
            }
        }
        const auto *draws = field(report, "preview_draws");
        item.draws = !draws || !draws->IsBool() || draws->GetBool();
        if (const auto *time = field(report, "preview_time"); time && time->IsNumber())
            item.showsAt = std::max(0., time->GetDouble() - clock);
        if (!item.opened && items.size() == 1 && play.time == 0. && !play.playing)
            play.seek(item.showsAt);
        item.opened = true;
    }

    // Back to what the RUI shows with when nothing sets the argument.
    static void reset(RuiStageItem &item, RuiStageArgument &argument)
    {
        argument.touched = false;
        argument.assumed = !argument.declared && argument.preview;
        argument.value = argument.assumed ? *argument.preview : argument.initial;
        for (auto &trigger : item.triggers)
            trigger.values.erase(argument.offset);
        std::erase_if(item.triggers, [](const auto &trigger) { return trigger.values.empty(); });
        item.changed = true;
    }

    // Says why nothing shows, and offers the way back when the user's own value is the reason.
    void hidden_note(RuiStageItem &item)
    {
        std::vector<RuiStageArgument *> hiding;
        std::string names;
        for (auto &argument : item.arguments)
            if (argument.hides && argument.preview && at_playhead(item, argument) != *argument.preview)
            {
                hiding.push_back(&argument);
                names += (names.empty() ? "" : " and ") + argument.name;
            }
        if (!item.draws)
            ImGui::TextWrapped("No value tried so far makes this RUI show.");
        else if (hiding.empty())
            ImGui::TextWrapped("The RUI hides itself at this time.");
        else
            ImGui::TextWrapped("%s %s the RUI at this time.", names.c_str(), hiding.size() == 1 ? "hides" : "hide");
        if (item.draws && rui_button("Show it"))
        {
            for (auto *argument : hiding)
                reset(item, *argument);
            play.playing = false;
            play.seek(item.showsAt);
        }
    }

    void remove(int id)
    {
        std::erase_if(items, [&](const auto &item) { return item->id == id; });
        if (!current())
            selected = items.empty() ? -1 : items.back()->id;
    }

    long long last_frame() const { return std::llround(std::ceil(play.length * play.rate - 1e-6)); }

    std::string arguments(const RuiStageItem &item) const
    {
        J out(rapidjson::kObjectType);
        auto &alloc = out.GetAllocator();
        for (const auto &argument : item.arguments)
            if (argument.declared || argument.touched || (!argument.assumed && argument.value != argument.initial))
                out.AddMember(V(std::to_string(argument.offset).c_str(), alloc),
                              rui_stage_json(argument.value, alloc), alloc);
        out.AddMember("@created", clock, alloc);
        if (!item.triggers.empty())
        {
            auto ordered = item.triggers;
            std::stable_sort(ordered.begin(), ordered.end(),
                             [](const auto &a, const auto &b) { return a.time < b.time; });
            V changes(rapidjson::kArrayType);
            for (const auto &trigger : ordered)
            {
                V values(rapidjson::kObjectType), change(rapidjson::kObjectType);
                for (const auto &[offset, value] : trigger.values)
                    values.AddMember(V(std::to_string(offset).c_str(), alloc), rui_stage_json(value, alloc), alloc);
                change.AddMember("time", clock + trigger.time, alloc);
                change.AddMember("arguments", std::move(values), alloc);
                changes.PushBack(std::move(change), alloc);
            }
            out.AddMember("@changes", std::move(changes), alloc);
        }
        return json(out);
    }

    void restart()
    {
        for (auto &item : items)
            item->changed = true;
    }

    // Asks for the frames that are missing and takes the ones that arrived.
    void evaluate(const std::string &python)
    {
        const long long head = play.frame();
        // Playing past the end without a loop extends the timeline, so keep 1 second simulated ahead.
        const auto second = static_cast<long long>(std::ceil(play.rate));
        const bool extending = play.playing && !play.loop && !play.reverse && !capture;
        const long long need = extending ? std::max(last_frame(), head + second) : last_frame();
        for (auto &entry : items)
        {
            auto &item = *entry;
            RuiLiveReply reply;
            while (item.running && rui_live_eval().take(item.request, reply, false))
            {
                if (item.fresh && (!reply.frames.empty() || !reply.error.empty()))
                {
                    item.fresh = false;
                    item.frames.clear();
                    item.error.clear();
                }
                if (reply.hasReport)
                {
                    rebase(item, &reply.report);
                    learn(item, reply.report);
                }
                for (auto &[time, frame] : reply.frames)
                    item.frames.insert_or_assign(std::llround((time - clock) * play.rate),
                                                 std::make_shared<const J>(std::move(frame)));
                if (!reply.error.empty())
                    item.error = reply.error;
                if (reply.done || !reply.error.empty())
                    item.running = false;
                reply = {};
            }
            // While a control is dragged, let each request reach the playhead before the next replaces it, so the
            // canvas follows the drag.
            const bool settled = !item.running || (!item.fresh && item.frames.contains(head));
            const bool wanted = item.changed || item.remeasure;
            const bool send = wanted && (settled || !ImGui::IsAnyItemActive());
            if (!send && (wanted || item.running || !item.error.empty() || item.asked >= need))
                continue;
            const long long first = send ? 0 : item.asked + 1, last = extending ? need + second : need;
            std::vector<double> times;
            for (long long i = first; i <= last; ++i)
                times.push_back(clock + double(i) / play.rate);
            if (item.changed)
                item.measures.clear(); // sizes measured for other values
            item.revision += send;
            item.changed = item.remeasure = false;
            item.error.clear();
            item.fresh = item.fresh || send;
            try
            {
                item.request = rui_live_eval().request(python, "stage-" + std::to_string(item.id), item.path,
                                                       arguments(item), times, item.request, 1. / play.rate,
                                                       item.measures.request());
                item.asked = last;
                item.running = true;
            }
            catch (const std::exception &cause)
            {
                item.error = cause.what();
                item.running = false;
            }
        }
    }

    // The frame to show, or nothing while it is still being simulated.
    static std::shared_ptr<const J> frame(const RuiStageItem &item, long long index)
    {
        if (item.fresh && item.running)
            return {};
        if (const auto exact = item.frames.find(index); exact != item.frames.end())
            return exact->second;
        if (item.running || item.frames.empty())
            return {};
        auto after = item.frames.upper_bound(index);
        return after == item.frames.begin() ? after->second : std::prev(after)->second;
    }

    bool ready(long long index) const
    {
        return std::all_of(items.begin(), items.end(), [&](const auto &item) {
            if (!item->visible || item->live)
                return true;
            return !item->changed && !item->remeasure && ((!item->running && !item->fresh) || frame(*item, index));
        });
    }

    void compose(ID3D11Device *device, const std::string &python)
    {
        if (composing.valid() && composing.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
        {
            try
            {
                auto done = composing.get();
                for (auto &[id, preview, hidden] : done.previews)
                    for (auto &item : items)
                        if (item->id == id)
                        {
                            preview.selectedJob = -1;
                            item->preview = std::move(preview);
                            item->hidden = hidden;
                            // The callback calculated with a size only the renderer knows: evaluate again with it.
                            if (item->approximate && !item->changed && item->composing == item->revision)
                                item->remeasure |= item->measures.learn(item->preview);
                        }
                composedFrame = done.frame;
                composedFrom = wantedFrom;
                composedKey = wantedKey;
                ++serial;
            }
            catch (const std::exception &cause)
            {
                status = cause.what();
                composedKey = wantedKey;
            }
        }
        if (composing.valid())
            return;
        const auto head = play.frame();
        if (!ready(head))
            return;
        std::vector<std::pair<int, const J *>> key;
        std::vector<Part> parts;
        std::ostringstream values, files;
        bool arrived = false;
        for (auto &item : items)
        {
            if (!item->visible)
                continue;
            auto shown = item->live ? std::shared_ptr<const J>() : frame(*item, head);
            auto &pending = item->preview.pendingDirectories;
            if (!pending.empty() && std::all_of(pending.begin(), pending.end(), [](const auto &job) {
                    return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                }))
            {
                pending.clear();
                arrived = true;
            }
            item->replayed = item->approximate = false;
            if (shown)
            {
                const auto *evaluated = native_rui_preview::field(*shown, "evaluated");
                item->replayed = !evaluated || !evaluated->IsBool() || evaluated->GetBool();
                item->approximate = native_rui_preview::MeasureFeedback::approximate(*shown);
            }
            item->composing = item->revision;
            values << item->id << ' ' << item->revision << ' ';
            files << item->id << ' ' << item->filesRevision << ' ';
            key.emplace_back(item->id, item->live ? item->live.get() : shown ? shown.get() : item->base.get());
            parts.push_back({item->id, item->path, item->base, std::move(shown), item->tree, item->preview.pipeline,
                             item->packages, item->inputs});
        }
        if (key == composedKey && !arrived)
        {
            composedFrame = head;
            return;
        }
        wantedKey = std::move(key);
        arrivals += arrived;
        values << arrivals;
        wantedFrom = {values.str(), files.str()};
        Microsoft::WRL::ComPtr<ID3D11Device> gpu = device;
        composing = std::async(std::launch::async, [parts = std::move(parts), gpu, python, head] {
            Composed done;
            done.frame = head;
            for (const auto &part : parts)
            {
                J project;
                project.CopyFrom(*part.base, project.GetAllocator());
                auto inputs = part.inputs;
                inputs.dummyText = false; // text the game leaves empty stays empty
                const auto *hidden = part.frame ? native_rui_preview::field(*part.frame, "hidden") : nullptr;
                done.previews.emplace_back(part.id,
                                           part.frame
                                               ? load_played_rui_preview(project, *part.frame, part.path, gpu.Get(),
                                                                         part.packages, inputs, python, part.tree,
                                                                         part.pipeline)
                                               : load_native_rui_preview(project, part.path, gpu.Get(), part.packages,
                                                                         inputs, python, part.tree, part.pipeline),
                                           hidden && hidden->IsBool() && hidden->GetBool());
            }
            return done;
        });
    }

    static bool drawable(const RuiStageItem &item)
    {
        const auto &preview = item.preview;
        return item.visible && preview.error.empty() && std::isfinite(preview.width) &&
               std::isfinite(preview.height) && preview.width > 0.f && preview.height > 0.f;
    }

    // Visible RUIs in the order the engine submits them: draw group, signed sort key, then creation.
    std::vector<RuiStageItem *> ordered()
    {
        std::vector<std::tuple<int, int, RuiStageItem *>> keyed;
        for (auto &item : items)
            if (drawable(*item) && !item->hidden)
            {
                const auto *place = placement(*item);
                const auto *sort = place ? native_rui_preview::field(*place, "sort_key") : nullptr;
                keyed.emplace_back(rui_draw_group(place),
                                   sort && sort->IsNumber() ? int(std::int16_t(sort->GetDouble())) : 0, item.get());
            }
        std::stable_sort(keyed.begin(), keyed.end(), [](const auto &a, const auto &b) {
            return std::tie(std::get<0>(a), std::get<1>(a)) < std::tie(std::get<0>(b), std::get<1>(b));
        });
        std::vector<RuiStageItem *> out;
        for (const auto &entry : keyed)
            out.push_back(std::get<2>(entry));
        return out;
    }

    ImVec2 natural() const
    {
        ImVec2 size{};
        for (const auto &item : items)
            if (drawable(*item))
                size = {std::max(size.x, item->preview.width), std::max(size.y, item->preview.height)};
        return size;
    }

    void paint(ImDrawList &list, ImVec2 stage)
    {
        const auto base = natural();
        const float unit = std::min(stage.x / base.x, stage.y / base.y);
        const auto layer = [&](RuiStageItem &item, float lift, const auto &place) {
            auto &preview = item.preview;
            const float scale = unit * item.scale;
            const ImVec2 extent{preview.width * scale, preview.height * scale};
            const ImVec2 origin{(stage.x - extent.x) * .5f + item.offset.x * stage.x,
                                (stage.y - extent.y) * .5f + item.offset.y * stage.y};
            const auto surface = rui_stage_projection(placement(item));
            const auto from = list.VtxBuffer.Size;
            // The unselected path of paint_layers with a surface draws native layers only, no editor outlines.
            native_rui_preview::paint_layers(preview, &list, origin, scale, {}, use_additive_preview(preview), &surface,
                                             extent.x, extent.y);
            if constexpr (!std::is_same_v<std::decay_t<decltype(place)>, std::nullptr_t>)
                for (int i = from; i < list.VtxBuffer.Size; ++i)
                {
                    auto &at = list.VtxBuffer[i].pos;
                    at = place(item, surface, ImVec2{(at.x - origin.x) / extent.x, (at.y - origin.y) / extent.y}, at,
                               lift);
                }
        };
        const auto shown = ordered();
        if (view == 0)
        {
            for (auto *item : shown)
                layer(*item, 0.f, nullptr);
            return;
        }

        // An orthographic orbit keeps every quad affine, so textures and glyphs stay undistorted.
        // Angles count from the front: the side of the first RUI's surface that reads left to right.
        float y = yaw * std::numbers::pi_v<float> / 180.f, p = pitch * std::numbers::pi_v<float> / 180.f;
        if (view == 2 && !shown.empty())
        {
            const auto surface = rui_stage_projection(placement(*shown.front()));
            const auto left = surface.point(0.f, .5f), rightmost = surface.point(1.f, .5f);
            const auto upper = surface.point(.5f, 0.f), lower = surface.point(.5f, 1.f);
            const float front = std::atan2(rightmost[0] - left[0], left[1] - rightmost[1]);
            const float lean = (upper[0] - lower[0]) * std::cos(front) + (upper[1] - lower[1]) * std::sin(front);
            y += front;
            p += std::atan2(lean, upper[2] - lower[2]);
        }
        const Vec3 right{std::sin(y), -std::cos(y), 0.f},
            up{std::cos(y) * std::sin(p), std::sin(y) * std::sin(p), std::cos(p)};
        Vec3 low{FLT_MAX, FLT_MAX, FLT_MAX}, high{-FLT_MAX, -FLT_MAX, -FLT_MAX};
        const auto grow = [&](const Vec3 &at) {
            for (unsigned i = 0; i < 3; ++i)
            {
                low[i] = std::min(low[i], at[i]);
                high[i] = std::max(high[i], at[i]);
            }
        };
        const auto stacked = [&](ImVec2 at, float lift) { return Vec3{-lift * stage.y, -at.x, -at.y}; };
        const auto surfacePoint = [](const native_rui_preview::Projection &surface, ImVec2 uv) {
            auto at = surface.point(uv.x, uv.y);
            for (unsigned i = 0; i < 3; ++i)
                at[i] += surface.origin[i];
            return at;
        };
        float top = 0.f;
        std::vector<std::pair<RuiStageItem *, float>> levels;
        for (auto *item : shown)
        {
            levels.emplace_back(item, top);
            top += layerGap * float(item->preview.layers.size() - (item->preview.layers.empty() ? 0 : 1)) + itemGap;
            if (view == 2)
            {
                const auto surface = rui_stage_projection(placement(*item));
                constexpr int steps = 16; // samples of a curved surface's bounds; planes need only their corners
                for (int u = 0; u <= steps; ++u)
                    for (int w = 0; w <= steps; ++w)
                        grow(surfacePoint(surface, {float(u) / steps, float(w) / steps}));
            }
        }
        if (view == 1)
        {
            grow(stacked({0.f, 0.f}, 0.f));
            grow(stacked(stage, std::max(0.f, top - itemGap)));
        }
        Vec3 centre{};
        float radius = 0.f;
        for (unsigned i = 0; i < 3; ++i)
        {
            centre[i] = (low[i] + high[i]) * .5f;
            radius += (high[i] - low[i]) * (high[i] - low[i]) * .25f;
        }
        const float scale = std::min(stage.x, stage.y) * .5f / std::max(std::sqrt(radius), 1e-6f);
        const auto camera = [&](const Vec3 &at) {
            float a = 0.f, b = 0.f;
            for (unsigned i = 0; i < 3; ++i)
            {
                a += (at[i] - centre[i]) * right[i];
                b += (at[i] - centre[i]) * up[i];
            }
            return ImVec2{stage.x * .5f + a * scale, stage.y * .5f - b * scale};
        };
        for (const auto &[item, level] : levels)
        {
            if (view == 2)
            {
                layer(*item, 0.f, [&](const RuiStageItem &, const native_rui_preview::Projection &surface, ImVec2 uv,
                                      ImVec2, float) { return camera(surfacePoint(surface, uv)); });
                continue;
            }
            auto all = std::move(item->preview.layers);
            float lift = level;
            for (auto &one : all)
            {
                item->preview.layers.clear();
                item->preview.layers.push_back(std::move(one));
                layer(*item, lift, [&](const RuiStageItem &, const native_rui_preview::Projection &, ImVec2, ImVec2 at,
                                       float height_) { return camera(stacked(at, height_)); });
                one = std::move(item->preview.layers.front());
                lift += layerGap;
            }
            item->preview.layers = std::move(all);
        }
    }

    // Everything but the composed frame that changes the stage's pixels.
    std::string signature(ImVec2 stage)
    {
        std::ostringstream key;
        key << stage.x << ' ' << stage.y << ' ' << view << ' ' << background;
        if (view)
            key << ' ' << yaw << ' ' << pitch << ' ' << itemGap << ' ' << layerGap;
        for (const float channel : colour)
            key << ' ' << channel;
        key << ' ' << backdrop.texture.GetSRV();
        for (const auto &item : items)
        {
            key << ' ' << item->id << item->visible << item->offset.x << ',' << item->offset.y << ',' << item->scale;
            if (const auto *place = placement(*item))
                key << json(*place);
        }
        return key.str();
    }

    // Draws the part of the stage inside `region`, with the stage scaled to `stage` pixels.
    void compose_target(ID3D11Device *device, native_rui_preview::StageTarget &out, ImVec2 stage, ImRect region,
                        bool withBackground = true)
    {
        out.resize(device, unsigned(region.GetWidth()), unsigned(region.GetHeight()));
        ImDrawList list(ImGui::GetDrawListSharedData());
        list._ResetForNewFrame();
        list.PushTexture(ImGui::GetIO().Fonts->TexRef);
        list.PushClipRect({std::max(0.f, region.Min.x), std::max(0.f, region.Min.y)},
                          {std::min(stage.x, region.Max.x), std::min(stage.y, region.Max.y)});
        if (withBackground && background == 2 && backdrop.texture.GetSRV())
        {
            // Cover the stage without distorting the image.
            const float cover = std::max(stage.x / backdrop.texture.width, stage.y / backdrop.texture.height);
            const ImVec2 half{backdrop.texture.width * cover * .5f, backdrop.texture.height * cover * .5f};
            list.AddImage(reinterpret_cast<ImTextureID>(backdrop.texture.GetSRV()),
                          {stage.x * .5f - half.x, stage.y * .5f - half.y},
                          {stage.x * .5f + half.x, stage.y * .5f + half.y});
        }
        paint(list, stage);
        list.PopClipRect();
        list.PopTexture();
        const bool solid = withBackground && background != 0;
        out.render(device, list,
                   {solid && background == 1 ? colour[0] : 0.f, solid && background == 1 ? colour[1] : 0.f,
                    solid && background == 1 ? colour[2] : 0.f, solid ? 1.f : 0.f},
                   region.Min);
    }

    void reset_framing()
    {
        zoom = 0.f;
        pan = {};
        content = {};
        measuredFrames.clear();
        drawn.clear(); // measure the frame on screen again
    }

    bool render(ID3D11Device *device)
    {
        const auto size = natural();
        if (size.x <= 0.f || size.y <= 0.f)
            return false;
        const ImVec2 stage{float(width > 0 ? width : int(std::ceil(size.x))),
                           float(height > 0 ? height : int(std::ceil(size.y)))};
        // The framing only grows while the same RUIs are shown, so it does not follow the animation.
        std::ostringstream shown;
        shown << stage.x << ' ' << stage.y << ' ' << view;
        for (const auto &item : items)
            shown << ' ' << item->id << item->visible;
        shown << ' ' << composedFrom.second;
        if (shown.str() != contentKey)
        {
            contentKey = shown.str();
            content = {};
            measuredFrames.clear();
            frameLow = frameHigh = {};
            drawn.clear();
        }
        const auto look = signature(stage);
        auto key = std::to_string(serial) + ' ' + look;
        if (key != drawn || !target.view)
        {
            compose_target(device, target, stage, {{0.f, 0.f}, stage});
            drawn = std::move(key);
        }
        measure(device, stage, look);
        return true;
    }

    // Includes each frame of the timeline in the framing once, from the pixels it draws.
    void measure(ID3D11Device *device, ImVec2 stage, const std::string &look)
    {
        if (look != measuredKey)
        {
            measuredKey = look;
            content = {};
            measuredFrames.clear();
            measuringFrame = -1;
        }
        if (composedFrom.first != measuredValues) // a copy on its way shows the old values
        {
            measuredValues = composedFrom.first;
            measuredFrames.clear();
            measuringFrame = -1;
        }
        auto &source = background == 0 ? target : probe;
        const bool first = measuredFrames.empty() && !native_rui_preview::ContentBounds::valid(frameLow, frameHigh);
        const auto finish = [&](bool wait) {
            auto grown = content;
            if (!source.measure(device, grown, wait))
                return;
            if (measuringFrame >= 0)
            {
                content = grown;
                measuredFrames.insert(measuringFrame);
            }
        };
        if (source.measuring)
            finish(false);
        if (source.measuring || composedFrame < 0 || measuredFrames.contains(composedFrame))
            return;
        if (&source == &probe)
            compose_target(device, probe, stage, {{0.f, 0.f}, stage}, false);
        source.begin_measure(device);
        measuringFrame = composedFrame;
        if (first)
            finish(true); // the RUI appears framed
    }

    // ------------------------------------------------------------ values

    RuiStageValue at_playhead(const RuiStageItem &item, const RuiStageArgument &argument) const
    {
        auto value = argument.value;
        double latest = -1.;
        for (const auto &trigger : item.triggers)
            if (trigger.time <= play.time + 1e-9 && trigger.time >= latest)
                if (const auto set = trigger.values.find(argument.offset); set != trigger.values.end())
                {
                    value = set->second;
                    latest = trigger.time;
                }
        return value;
    }

    RuiStageTrigger &trigger_at_playhead(RuiStageItem &item, const std::string &label)
    {
        const double time = double(play.frame()) / play.rate;
        for (auto &trigger : item.triggers)
            if (std::abs(trigger.time - time) * play.rate < .5)
                return trigger;
        item.triggers.push_back({nextId++, time, label, {}});
        return item.triggers.back();
    }

    void set(RuiStageItem &item, RuiStageArgument &argument, RuiStageValue value)
    {
        if (fromPlayhead)
        {
            play.playing = false; // a drag must keep writing to one trigger
            trigger_at_playhead(item, argument.name).values.insert_or_assign(argument.offset, std::move(value));
        }
        else
        {
            argument.value = std::move(value);
            argument.touched = true;
            argument.assumed = false;
        }
        item.changed = true;
    }

    bool edit(RuiStageItem &item, RuiStageArgument &argument)
    {
        auto value = at_playhead(item, argument);
        bool changed = false;
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (auto *flag = std::get_if<bool>(&value))
            changed = ImGui::Checkbox("##value", flag);
        else if (auto *whole = std::get_if<long long>(&value))
        {
            // Instance storage: int is signed 32 bit, wall time and font hash are unsigned 32 bit.
            const bool isSigned = argument.kind == 4;
            const long long least = isSigned ? std::numeric_limits<std::int32_t>::min() : 0;
            const long long most = isSigned ? std::numeric_limits<std::int32_t>::max()
                                            : static_cast<long long>(std::numeric_limits<std::uint32_t>::max());
            changed = ImGui::DragScalar("##value", ImGuiDataType_S64, whole, .1f, &least, &most, "%lld",
                                        ImGuiSliderFlags_AlwaysClamp);
        }
        else if (auto *number = std::get_if<double>(&value))
        {
            if (argument.kind == 9)
            {
                // Shown against the timeline; the RUI receives the absolute game time.
                double shown = *number - clock;
                const float button = ImGui::CalcTextSize("Now").x + ImGui::GetStyle().FramePadding.x * 2.f;
                ImGui::SetNextItemWidth(-button - spacing);
                // Game time is a 32-bit float: where it cannot tell 2 frames apart, the time only means before
                // or after everything.
                const float stored = std::abs(float(*number));
                const bool endless =
                    double(std::nextafter(stored, std::numeric_limits<float>::infinity())) - double(stored) >
                    1. / play.rate;
                if (ImGui::DragScalar("##value", ImGuiDataType_Double, &shown, .01f, nullptr, nullptr,
                                      !endless ? "%.7g s" : *number < 0. ? "Never" : "No end"))
                {
                    *number = shown + clock;
                    changed = true;
                }
                tip("Game time, measured from 0 s on the timeline.");
                ImGui::SameLine(0, spacing);
                if (ImGui::Button("Now"))
                {
                    *number = clock + play.time;
                    changed = true;
                }
                RSR_TUT_TARGET("nativerui.live.now");
                tip("Set to the playhead.");
            }
            else
                changed = ImGui::DragScalar("##value", ImGuiDataType_Double, number, .01f, nullptr, nullptr, "%.4f");
            changed = changed && std::isfinite(*number);
        }
        else if (auto *channels = std::get_if<std::vector<double>>(&value))
        {
            if (argument.kind == 8)
            {
                std::array<float, 4> rgba{};
                for (std::size_t i = 0; i < rgba.size(); ++i)
                    rgba[i] = float((*channels)[i]);
                if (ImGui::ColorEdit4("##value", rgba.data(),
                                      ImGuiColorEditFlags_Float | ImGuiColorEditFlags_HDR |
                                          ImGuiColorEditFlags_AlphaPreviewHalf))
                {
                    channels->assign(rgba.begin(), rgba.end());
                    changed = true;
                }
            }
            else
                changed = ImGui::DragScalarN("##value", ImGuiDataType_Double, channels->data(), int(channels->size()),
                                             .01f, nullptr, nullptr, "%.3f");
        }
        else
            changed = ImGui::InputText("##value", &std::get<std::string>(value));
        if (changed)
            set(item, argument, std::move(value));
        return changed;
    }

    void values(RuiStageItem &item)
    {
        const char *scopes[] = {"Whole timeline", "From playhead"};
        const char *help[] = {"Edits are set when the RUI is created.",
                              "Edits become a trigger at the playhead, like a script setting them at that moment."};
        int scope = fromPlayhead;
        if (rsr::ui::segmented("edit-scope", &scope, scopes, 2, nullptr, help))
            fromPlayhead = scope != 0;
        if (ImGui::BeginTable("arguments", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_BordersInnerH))
        {
            float widest = 0.f;
            for (const auto &argument : item.arguments)
                widest = std::max(widest, ImGui::CalcTextSize(argument.name.c_str()).x);
            const float share = std::clamp(widest / std::max(1.f, ImGui::GetContentRegionAvail().x), .42f, .55f);
            ImGui::TableSetupColumn("name", 0, share);
            ImGui::TableSetupColumn("value", 0, 1.f - share);
            for (auto &argument : item.arguments)
            {
                ImGui::PushID(int(argument.offset));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::AlignTextToFramePadding();
                const bool assumed = argument.assumed && at_playhead(item, argument) == argument.value;
                const bool modified = !assumed && at_playhead(item, argument) != argument.initial;
                const auto label = ImGui::GetCursorScreenPos();
                const float room = ImGui::GetContentRegionAvail().x;
                if (ImGui::Selectable("##name", false, ImGuiSelectableFlags_None, {0.f, ImGui::GetFrameHeight()}))
                    ImGui::OpenPopup("argument");
                if (ImGui::IsItemHovered())
                {
                    std::string note;
                    if (assumed)
                        note = "\nPreview value" +
                               (argument.source.empty() || argument.source == "sample" ? std::string()
                                                                                       : " from " + argument.source) +
                               (argument.hides ? "\nIts stored default hides the RUI" : "");
                    ImGui::SetTooltip("%s\n%s, byte %u%s\nClick for options", argument.name.c_str(),
                                      argument.type.c_str(), argument.offset, note.c_str());
                }
                rsr::ui::text_fit(ImGui::GetWindowDrawList(), {label.x, label.y + ImGui::GetStyle().FramePadding.y},
                                  label.x + room, modified  ? rsr::ui::brand_tok().orange
                                  : assumed ? rsr::ui::tok().accent
                                            : rsr::ui::tok().text,
                                  argument.name.c_str());
                if (ImGui::BeginPopup("argument"))
                {
                    if (argument.preview && !argument.declared && !argument.assumed &&
                        ImGui::MenuItem("Use the preview value"))
                        reset(item, argument);
                    if (ImGui::MenuItem("Reset to default"))
                    {
                        reset(item, argument);
                        if (argument.assumed)
                        {
                            argument.value = argument.initial;
                            argument.assumed = false;
                            argument.touched = true;
                        }
                    }
                    if (ImGui::MenuItem("Add trigger at playhead"))
                    {
                        auto value = at_playhead(item, argument);
                        if (auto *flag = std::get_if<bool>(&value))
                            *flag = !*flag;
                        trigger_at_playhead(item, argument.name)
                            .values.insert_or_assign(argument.offset, std::move(value));
                        item.changed = true;
                    }
                    ImGui::EndPopup();
                }
                ImGui::TableNextColumn();
                edit(item, argument);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        if (std::any_of(item.arguments.begin(), item.arguments.end(), [](const auto &row) { return row.assumed; }))
        {
            ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().accent);
            ImGui::TextWrapped("Names in this color hold preview values.");
            ImGui::PopStyleColor();
            tip("The game's scripts set these. RUT picked values that let the RUI show.");
        }
        if (item.arguments.empty())
            ImGui::TextDisabled("This RUI has no arguments a script can set.");
        if (std::any_of(item.arguments.begin(), item.arguments.end(), [&](const auto &row) {
                return !row.touched && row.value == row.initial && item.preview.numericSamples.contains(row.offset);
            }))
        {
            if (rui_button("Use sample values"))
            {
                for (auto &argument : item.arguments)
                    if (const auto sample = item.preview.numericSamples.find(argument.offset);
                        sample != item.preview.numericSamples.end())
                        take_sample(item, argument, sample->second.value);
            }
            RSR_TUT_TARGET("nativerui.live.samples");
            tip("Fill unset numbers with the values the Edit preview uses.");
        }

        rui_look::heading("Triggers");
        int removeTrigger = -1;
        for (auto &trigger : item.triggers)
        {
            ImGui::PushID(trigger.id);
            const ImVec2 edge = ImGui::GetCursorScreenPos();
            const float inset = 14 * rui_look::sc();
            ImGui::Indent(inset);
            const float buttons = ImGui::CalcTextSize("GoRemove").x + ImGui::GetStyle().FramePadding.x * 4.f +
                                  ImGui::GetStyle().ItemSpacing.x * 2.f;
            const float timeWidth = ImGui::CalcTextSize("0000.000 s").x + ImGui::GetStyle().FramePadding.x * 2.f;
            ImGui::SetNextItemWidth(
                std::max(timeWidth, ImGui::GetContentRegionAvail().x - buttons - timeWidth - ImGui::GetStyle().ItemSpacing.x));
            ImGui::InputText("##label", &trigger.label);
            RSR_TUT_TARGET("nativerui.live.trigger_label");
            if (ImGui::IsItemHovered())
            {
                std::string summary;
                for (const auto &[offset, value] : trigger.values)
                    for (const auto &argument : item.arguments)
                        if (argument.offset == offset)
                        {
                            J scratch;
                            summary += (summary.empty() ? "" : "\n") + argument.name + " = " +
                                       json(rui_stage_json(value, scratch.GetAllocator()));
                        }
                ImGui::SetTooltip("%s", summary.c_str());
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(timeWidth);
            const double least = 0.;
            if (ImGui::DragScalar("##time", ImGuiDataType_Double, &trigger.time, .01f, &least, nullptr, "%.3f s"))
            {
                trigger.time = std::max(0., trigger.time);
                item.changed = true;
            }
            RSR_TUT_TARGET("nativerui.live.trigger_time");
            ImGui::SameLine();
            if (ImGui::Button("Go"))
                play.seek(trigger.time);
            ImGui::SameLine();
            if (ImGui::Button("Remove"))
                removeTrigger = trigger.id;
            ImGui::Unindent(inset);
            rui_look::fill(edge, {edge.x + 6 * rui_look::sc(), ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y},
                           rui_look::kGold);
            ImGui::PopID();
        }
        if (removeTrigger >= 0)
        {
            std::erase_if(item.triggers, [&](const auto &trigger) { return trigger.id == removeTrigger; });
            item.changed = true;
        }
        if (item.triggers.empty())
            ImGui::TextWrapped("Choose From playhead and change a value to make the RUI react at that moment.");

        rui_look::heading("States");
        std::string drop;
        for (const auto &[name, saved] : item.states)
        {
            ImGui::PushID(name.c_str());
            if (rui_button(name.c_str()))
            {
                if (fromPlayhead)
                {
                    auto &trigger = trigger_at_playhead(item, name);
                    trigger.label = name;
                    for (const auto &[offset, value] : saved)
                        trigger.values.insert_or_assign(offset, value);
                }
                else
                    for (auto &argument : item.arguments)
                        if (const auto value = saved.find(argument.offset); value != saved.end())
                        {
                            argument.value = value->second;
                            argument.assumed = false;
                            argument.touched = true;
                        }
                item.changed = true;
            }
            RSR_TUT_TARGET("nativerui.live.state");
            tip(fromPlayhead ? "Switch to this state at the playhead. Right-click to delete."
                             : "Apply this state. Right-click to delete.");
            if (ImGui::BeginPopupContextItem("state"))
            {
                if (ImGui::MenuItem("Delete state"))
                    drop = name;
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        if (!drop.empty())
            item.states.erase(drop);
        ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Save state").x - ImGui::GetStyle().FramePadding.x * 2.f -
                                ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputTextWithHint("##state-name", "State name", &stateName);
        (void)RSR_TUT_STRING("nativerui.live.state_name", &stateName);
        ImGui::SameLine();
        ImGui::BeginDisabled(stateName.empty());
        if (ImGui::Button("Save state"))
        {
            auto &saved = item.states[stateName];
            saved.clear();
            for (const auto &argument : item.arguments)
                saved.emplace(argument.offset, at_playhead(item, argument));
            stateName.clear();
        }
        RSR_TUT_TARGET("nativerui.live.save_state");
        ImGui::EndDisabled();
        tip("Keep the values at the playhead as a named state.");
    }

    void take_sample(RuiStageItem &item, RuiStageArgument &argument, const native_rui_preview::SampleNumber &sample)
    {
        if (argument.value != argument.initial)
            return;
        const auto scalar = std::holds_alternative<int>(sample)     ? double(std::get<int>(sample))
                            : std::holds_alternative<float>(sample) ? double(std::get<float>(sample))
                                                                    : 0.;
        if (auto *flag = std::get_if<bool>(&argument.value))
            *flag = scalar != 0.;
        else if (auto *whole = std::get_if<long long>(&argument.value))
            *whole = static_cast<long long>(scalar);
        else if (auto *number = std::get_if<double>(&argument.value))
            *number = scalar;
        else if (auto *channels = std::get_if<std::vector<double>>(&argument.value))
        {
            if (const auto *from = std::get_if<std::vector<float>>(&sample); from && from->size() == channels->size())
                channels->assign(from->begin(), from->end());
        }
        item.changed = true;
    }

    // ------------------------------------------------------------ capture

    // The dialog confirms overwriting the name as typed; a name completed here must not replace another file.
    fs::path save_path(const wchar_t *extension)
    {
        const auto chosen = path_utf8(pick(false, true));
        if (chosen.empty())
            return {};
        auto path = chosen;
        path.replace_extension(extension);
        if (path != chosen && fs::exists(path))
        {
            status = path_text(path, false) + " already exists. Choose it in the list to replace it.";
            return {};
        }
        return path;
    }

    void begin_video()
    {
        const auto path = save_path(captureFormat == 0 ? L".mp4" : L".png");
        if (path.empty())
            return;
        const double from = captureRange ? captureFrom : 0., to = captureRange ? captureTo : play.length;
        captureFrom = std::clamp(std::min(from, to), 0., play.length);
        captureTo = std::clamp(std::max(from, to), 0., play.length);
        captureReturn = play.time;
        captureFrame = std::llround(captureFrom * play.rate);
        play.playing = false;
        capture = std::make_unique<native_rui_preview::CaptureWriter>(path, target.width, target.height, play.rate,
                                                                      captureFormat == 0, captureQuality);
        status = "Capturing " + path_text(path.filename()) + "...";
    }

    long long capture_end() const { return std::max(captureFrame, std::llround(captureTo * play.rate) - 1); }

    // Captures step through exact frames, so the file does not depend on how fast this computer is.
    void capture_step(ID3D11Device *device)
    {
        if (still.valid() && still.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            status = still.get();
        if (!capture)
            return;
        std::string problem;
        if (capture->ended(problem))
        {
            status = !problem.empty()      ? problem
                     : capture->cancelled ? "Capture cancelled."
                                          : "Saved " + path_text(capture->path, false);
            capture.reset();
            play.seek(captureReturn);
            return;
        }
        play.time = double(captureFrame) / play.rate;
        const bool resolved = std::all_of(items.begin(), items.end(), [](const auto &item) {
            return !item->visible || item->preview.pendingDirectories.empty();
        });
        if (composedFrame != play.frame() || composing.valid() || !resolved || !ready(play.frame()) ||
            !capture->ready())
            return;
        try
        {
            if (target.width != capture->width || target.height != capture->height)
                throw Error("The stage size changed during the capture.");
            capture->submit(target.pixels(device));
            if (captureFrame >= std::llround(captureTo * play.rate) - 1)
                capture->close();
            else
                ++captureFrame;
        }
        catch (const std::exception &cause)
        {
            capture->cancel();
            status = cause.what();
        }
    }

    void save_still(ID3D11Device *device)
    {
        const auto path = save_path(L".png");
        if (path.empty())
            return;
        try
        {
            still = std::async(std::launch::async,
                               [path, w = target.width, h = target.height, pixels = target.pixels(device)] {
                                   try
                                   {
                                       native_rui_preview::CaptureWriter::save_png(path, w, h, pixels);
                                       return "Saved " + path_text(path, false);
                                   }
                                   catch (const std::exception &cause)
                                   {
                                       return std::string(cause.what());
                                   }
                               });
        }
        catch (const std::exception &cause)
        {
            status = cause.what();
        }
    }

    // ------------------------------------------------------------ panels

    static void image_field(const char *id, std::string &path, RuiImageLayer &image, ID3D11Device *device)
    {
        ImGui::PushID(id);
        ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Browse").x - ImGui::GetStyle().FramePadding.x * 2.f -
                                ImGui::GetStyle().ItemSpacing.x);
        ImGui::InputTextWithHint("##path", "Image or screenshot", &path);
        bool load = ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SameLine();
        if (ImGui::Button("Browse"))
            if (const auto chosen = pick(); !chosen.empty())
            {
                path = chosen;
                load = true;
            }
        if (load)
            image = path.empty() ? RuiImageLayer{} : load_rui_image(device, path_utf8(path));
        if (!image.error.empty())
            ImGui::TextWrapped("%s", image.error.c_str());
        ImGui::PopID();
    }

    void compare_panel(ID3D11Device *device)
    {
        rui_look::heading("Background");
        const char *kinds[] = {"None", "Colour", "Image"};
        rsr::ui::segmented("background", &background, kinds, 3);
        if (background == 1)
        {
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::ColorEdit3("##background-colour", colour.data());
        }
        else if (background == 2)
            image_field("background-image", backdropPath, backdrop, device);
        rui_look::heading("Reference");
        image_field("reference-image", referencePath, reference, device);
        ImGui::BeginDisabled(!reference.texture.GetSRV());
        ImGui::Checkbox("Show reference", &compare);
        (void)RSR_TUT_BOOL("nativerui.live.show_reference", &compare);
        tip("Drawn over the finished stage. It never changes the RUI or a capture.");
        const char *modes[] = {"Overlay", "Wipe", "Blink", "Difference"};
        rsr::ui::segmented("compare-mode", &compareMode, modes, 4);
        const float label = ImGui::CalcTextSize("Position").x + ImGui::GetStyle().ItemInnerSpacing.x;
        ImGui::PushItemWidth(-label);
        if (compareMode == 0)
            ImGui::SliderFloat("Opacity", &opacity, 0.f, 1.f, "%.2f");
        else if (compareMode == 1)
            ImGui::SliderFloat("Split", &wipe, 0.f, 1.f, "%.2f");
        else if (compareMode == 3)
        {
            const float least = 0.f;
            ImGui::DragScalar("Gain", ImGuiDataType_Float, &gain, .05f, &least, nullptr, "%.2f x");
            tip("Black means identical. Raise the gain to see small differences.");
        }
        if (compareMode == 0) RSR_TUT_TARGET("nativerui.live.reference_opacity");
        if (compareMode == 1) RSR_TUT_TARGET("nativerui.live.split");
        if (compareMode == 3) RSR_TUT_TARGET("nativerui.live.gain");
        ImGui::DragFloat2("Position", &referenceOffset.x, .001f, 0.f, 0.f, "%.3f");
        RSR_TUT_TARGET("nativerui.live.reference_position");
        const float least = .001f;
        ImGui::DragScalar("Scale", ImGuiDataType_Float, &referenceScale, .002f, &least, nullptr, "%.3f");
        RSR_TUT_TARGET("nativerui.live.reference_scale");
        ImGui::PopItemWidth();
        if (rui_button("Fit to stage"))
        {
            referenceOffset = {};
            referenceScale = 1.f;
        }
        RSR_TUT_TARGET("nativerui.live.reference_fit");
        ImGui::SameLine();
        if (rui_button("Match stage size"))
        {
            width = int(reference.texture.width);
            height = int(reference.texture.height);
        }
        RSR_TUT_TARGET("nativerui.live.match_size");
        tip("Draw the stage at the screenshot's resolution.");
        ImGui::EndDisabled();
    }

    void stage_panel()
    {
        rui_look::heading("Stage");
        if (!typingSize)
            typedSize = {int(target.width), int(target.height)};
        ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Pixels").x - ImGui::GetStyle().ItemInnerSpacing.x);
        ImGui::InputInt2("Pixels", typedSize.data());
        RSR_TUT_TARGET("nativerui.live.pixels");
        typingSize = ImGui::IsItemActive();
        if (ImGui::IsItemDeactivatedAfterEdit() && typedSize[0] > 0 && typedSize[1] > 0)
        {
            width = std::min(typedSize[0], D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
            height = std::min(typedSize[1], D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
        }
        tip("Game resolution the RUIs are drawn at.");
        if (rui_button("Use RUI size"))
            width = height = 0;
        RSR_TUT_TARGET("nativerui.live.rui_size");
        double base = clock;
        ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Game time at 0 s").x - ImGui::GetStyle().ItemInnerSpacing.x);
        if (ImGui::DragScalar("Game time at 0 s", ImGuiDataType_Double, &base, .1f, nullptr, nullptr, "%.3f s") &&
            std::isfinite(base))
        {
            // Times set on the timeline stay where they are on it.
            for (auto &item : items)
                for (auto &argument : item->arguments)
                    if (argument.kind == 9)
                    {
                        const auto move = [&](RuiStageValue &value) { std::get<double>(value) += base - clock; };
                        if (argument.value != argument.initial && !argument.assumed)
                            move(argument.value);
                        for (auto &trigger : item->triggers)
                            if (const auto set = trigger.values.find(argument.offset); set != trigger.values.end())
                                move(set->second);
                    }
            clock = base;
            restart();
        }
    }

    static void copy_placement(const J &from, J &to)
    {
        to.RemoveMember("script_placement");
        if (const auto *place = native_rui_preview::field(from, "script_placement"))
            to.AddMember("script_placement", V(*place, to.GetAllocator()), to.GetAllocator());
    }

    void placement_panel(RuiStageItem &item, J *open, bool &openDirty)
    {
        bool dirty = false;
        rui_placement_controls(item.project, dirty);
        if (dirty && open)
        {
            copy_placement(item.project, *open);
            openDirty = true;
        }
        if (view == 0)
        {
            rui_look::heading("On the stage");
            ImGui::PushItemWidth(-ImGui::CalcTextSize("Position").x - ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::DragFloat2("Position", &item.offset.x, .001f, 0.f, 0.f, "%.3f");
            RSR_TUT_TARGET("nativerui.live.item_position");
            const float least = .001f;
            ImGui::DragScalar("Scale", ImGuiDataType_Float, &item.scale, .002f, &least, nullptr, "%.3f");
            RSR_TUT_TARGET("nativerui.live.item_scale");
            ImGui::PopItemWidth();
            if (rui_button("Reset position"))
            {
                item.offset = {};
                item.scale = 1.f;
            }
        }
    }

    // ------------------------------------------------------------ live game data

    // Hands every RUI on the stage what the running game shows for it.
    void feed_from_game(const std::string &python)
    {
        liveStatus = liveGame.status();
        if (liveStatus.state != rsr::game::Session::State::Running)
        {
            if (!liveFeed.following.empty())
            {
                liveFeed.end();
                for (auto &item : items)
                    leave_game(*item);
            }
            connectedFrom = receivedFrom = 0.;
            liveError.clear();
            return;
        }
        const double now = ImGui::GetTime();
        std::vector<std::string> paths;
        for (const auto &item : items)
            if (std::find(paths.begin(), paths.end(), item->path) == paths.end())
                paths.push_back(item->path);
        if (paths.empty() || !liveError.empty())
            return;
        const auto before = liveFeed.following;
        try
        {
            liveFeed.follow(python, liveStatus.executable, liveStatus.pid, liveInstance, paths);
        }
        catch (const std::exception &cause)
        {
            liveError = cause.what();
            return;
        }
        if (connectedFrom == 0. || liveFeed.following != before)
        {
            connectedFrom = now; // a new set of RUIs connects anew
            receivedFrom = 0.;
        }
        bool connected = false;
        for (auto &item : items)
        {
            auto state = liveFeed.state(item->path);
            connected |= state.game || state.phase == "looking";
            item->livePhase = state.phase;
            item->liveNote = state.message;
            item->liveInstances = state.instances;
            if (!state.game)
            {
                if (item->live)
                    leave_game(*item);
            }
            else if (!item->live || item->liveUpdates != state.updates)
            {
                item->live = state.game;
                item->liveUpdates = state.updates;
                item->inputs.liveState = std::move(state.text);
                ++item->filesRevision;
            }
        }
        if (!connected)
            receivedFrom = 0.;
        else if (receivedFrom == 0.)
            receivedFrom = now;
    }

    static void leave_game(RuiStageItem &item)
    {
        item.live.reset();
        item.liveUpdates = 0;
        item.inputs.liveState.clear();
        ++item.filesRevision;
    }

    // The game's values become the RUI's own, so they stay after the game closes. Times stay on the timeline.
    void keep_game_values(RuiStageItem &item)
    {
        const auto *values = item.live ? native_rui_preview::field(*item.live, "arguments") : nullptr;
        if (!values)
            return;
        for (auto &argument : item.arguments)
            if (const auto *from = native_rui_preview::field(*values, std::to_string(argument.offset).c_str());
                from && argument.kind != 9)
                if (auto value = rui_stage_value(argument.kind, from))
                {
                    argument.value = std::move(*value);
                    argument.touched = true;
                    argument.assumed = false;
                }
        item.changed = true;
    }

    static void game_step(const char *name, const std::string &detail, double seconds, bool failed)
    {
        const auto at = ImGui::GetCursorScreenPos();
        const float right = at.x + ImGui::GetContentRegionAvail().x;
        char time[32];
        std::snprintf(time, sizeof time, "%.1f s", seconds);
        if (failed)
            ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().warn);
        ImGui::TextUnformatted(name);
        if (failed)
            ImGui::PopStyleColor();
        ImGui::GetWindowDrawList()->AddText({right - ImGui::CalcTextSize(time).x, at.y},
                                            ImGui::GetColorU32(rsr::ui::tok().dim), time);
        if (detail.empty())
            return;
        const auto line = ImGui::GetCursorScreenPos();
        ImGui::Dummy({right - line.x, ImGui::GetTextLineHeight()});
        tip(detail.c_str());
        rsr::ui::text_fit(ImGui::GetWindowDrawList(), line, right, ImGui::GetColorU32(rsr::ui::tok().dim),
                          detail.c_str());
    }

    void find_maps(const fs::path &root, const fs::path &mods)
    {
        if (mapSearch.valid())
        {
            if (mapSearch.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
                return;
            std::tie(maps, mapError) = mapSearch.get();
        }
        if (root == mapRoot && mods == mapMods)
            return;
        mapRoot = root;
        mapMods = mods;
        mapSearch = std::async(std::launch::async, [root, mods] {
            std::string error;
            std::vector<rsr::game::InstalledMap> found;
            try
            {
                found = rsr::game::installed_maps(root, mods, error);
            }
            catch (const std::exception &cause)
            {
                error = cause.what();
            }
            return std::pair{std::move(found), std::move(error)};
        });
    }

    void map_picker()
    {
        ImGui::SetNextItemWidth(-FLT_MIN);
        if (ImGui::BeginCombo("##game-map", liveSettings.map.empty() ? "Choose a map" : liveSettings.map.c_str(),
                              ImGuiComboFlags_HeightLarge))
        {
            if (ImGui::IsWindowAppearing())
            {
                mapFilter.clear();
                mapRoot.clear(); // look again, so maps added since are listed
                ImGui::SetKeyboardFocusHere();
            }
            ImGui::SetNextItemWidth(-FLT_MIN);
            ImGui::InputTextWithHint("##find-map", "Find a map", &mapFilter);
            const auto wanted = lower(mapFilter);
            for (const auto &map : maps)
            {
                if (!wanted.empty() && lower(map.name + " " + map.mod).find(wanted) == std::string::npos)
                    continue;
                ImGui::PushID(map.name.c_str());
                const bool chosen = !_stricmp(map.name.c_str(), liveSettings.map.c_str());
                if (ImGui::Selectable(map.name.c_str(), chosen))
                {
                    liveSettings.map = map.name;
                    rsr::game::save_live_settings(liveSettings);
                }
                if (!map.mod.empty())
                    tip(("From the mod " + map.mod).c_str());
                if (chosen && ImGui::IsWindowAppearing())
                    ImGui::SetScrollHereY();
                ImGui::PopID();
            }
            if (mapSearch.valid())
                ImGui::TextDisabled("Reading the installed maps");
            else if (maps.empty())
                ImGui::TextWrapped("%s", mapError.empty() ? "No maps found in this install." : mapError.c_str());
            ImGui::EndCombo();
        }
        tip("Map the game starts a listen server on.");
    }

    void game_panel()
    {
        using State = rsr::game::Session::State;
        if (!liveSettingsRead)
        {
            liveSettings = rsr::game::load_live_settings();
            liveSettingsRead = true;
        }
        const auto &session = liveStatus;
        ImGui::PushID("live-game");
        rui_look::heading("Live game data");
        const bool idle = session.state == State::Idle || session.state == State::Failed;
        if (idle)
        {
            const auto &options = map_live_test_settings();
            const auto root = map_live_game_folder(options);
            find_maps(root, map_live_mods_folder(options));
            if (root.empty())
            {
                ImGui::TextWrapped("Choose the game folder to start the game from here.");
                if (rui_button("Game folder..."))
                    if (auto chosen = universal_pick_game_install(); !chosen.empty())
                        universal_save_game_install(std::move(chosen));
            }
            else
            {
                map_picker();
                const bool known = mapSearch.valid() || std::any_of(maps.begin(), maps.end(), [&](const auto &map) {
                                       return !_stricmp(map.name.c_str(), liveSettings.map.c_str());
                                   });
                ImGui::BeginDisabled(!known || session.pid != 0);
                if (rui_primary_button("Start game"))
                    liveGame.start({root, options.executable, liveSettings.arguments, liveSettings.map, true});
                ImGui::EndDisabled();
                tip("Starts the game in the background on this map and shows its real values here. If the game is "
                    "already open, it connects to that one.");
                ImGui::SetNextItemWidth(-FLT_MIN);
                ImGui::InputTextWithHint("##game-options", "Start options", &liveSettings.arguments);
                if (ImGui::IsItemDeactivatedAfterEdit())
                    rsr::game::save_live_settings(liveSettings);
                tip("Start options. {map} is the chosen map.");
                if (!known)
                    ImGui::TextWrapped("%s is not in this install. Choose another map.", liveSettings.map.c_str());
            }
        }
        for (const auto &step : session.steps)
            game_step(step.name.c_str(), step.detail, step.seconds, step.failed);
        // The steps already tell how a game RUT started got here.
        if (!session.message.empty() && session.state != State::Working &&
            !(session.state == State::Running && session.ours))
        {
            if (session.state == State::Failed)
                ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().warn);
            ImGui::TextWrapped("%s", session.message.c_str());
            if (session.state == State::Failed)
                ImGui::PopStyleColor();
        }
        if (session.state == State::Working)
        {
            if (rui_button("Cancel"))
                liveGame.cancel();
            tip("Stops, and closes the game if RUT started it.");
        }
        if (session.state == State::Running)
        {
            const double now = ImGui::GetTime();
            auto *item = current();
            const bool reading = receivedFrom != 0.;
            const std::string note = !liveError.empty() ? liveError : item && !item->live ? item->liveNote : "";
            game_step("Connecting", reading ? "" : note, (reading ? receivedFrom : now) - connectedFrom,
                      !liveError.empty());
            if (reading)
                game_step(item && item->live ? "Receiving data" : "Waiting for the RUI", "", now - receivedFrom, false);
            if (item && !item->live && !note.empty())
                ImGui::TextWrapped("%s", note.c_str());
            if (item && item->live)
            {
                if (item->liveInstances > 1)
                {
                    int shown = liveInstance % item->liveInstances + 1;
                    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .5f);
                    if (ImGui::SliderInt("Copy on screen", &shown, 1, item->liveInstances, "%d",
                                         ImGuiSliderFlags_AlwaysClamp))
                        liveInstance = shown - 1;
                    tip("The game shows this RUI more than once.");
                }
                if (rui_button("Keep these values"))
                    keep_game_values(*item);
                tip("Copy the game's values to this RUI, so they stay when the game closes.");
            }
            if (!liveError.empty() && rui_button("Try again"))
                liveError.clear();
            if (rui_button("Disconnect"))
                liveGame.forget();
            tip("Stop reading and leave the game open.");
        }
        if (session.ours && session.pid && session.state != State::Working)
        {
            if (session.state == State::Running)
                ImGui::SameLine();
            if (rui_button(session.closing ? "End game now" : "Close game"))
                liveGame.close_game();
            tip(session.closing ? "The game was asked to close. This ends it at once." : "Close the game RUT started.");
        }
        ImGui::PopID();
    }

    void capture_panel(ID3D11Device *device)
    {
        ImGui::BeginDisabled(!target.view || capture != nullptr);
        ImGui::BeginDisabled(still.valid());
        RSR_TUT_TARGET_WINDOW("nativerui.live.capture");
        if (rui_button("Save still..."))
            save_still(device);
        RSR_TUT_TARGET("nativerui.live.still");
        ImGui::EndDisabled();
        tip("PNG of this frame at the stage size. With no background it keeps transparency.");
        rui_look::heading("Animation");
        const char *formats[] = {"MP4 video", "PNG sequence"};
        const char *help[] = {"H.264 video.", "One lossless PNG per frame, with transparency when there is no background."};
        rsr::ui::segmented("capture-format", &captureFormat, formats, 2, nullptr, help);
        if (captureFormat == 0)
        {
            ImGui::SetNextItemWidth(-ImGui::CalcTextSize("Quality").x - ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SliderInt("Quality", &captureQuality, 1, 100, "%d", ImGuiSliderFlags_AlwaysClamp);
            RSR_TUT_TARGET("nativerui.live.quality");
        }
        if (ImGui::Checkbox("Part of the timeline", &captureRange) && captureRange && captureTo <= captureFrom)
        {
            captureFrom = 0.;
            captureTo = play.length;
        }
        if (RSR_TUT_BOOL("nativerui.live.range", &captureRange) && captureRange && captureTo <= captureFrom) captureFrom = 0., captureTo = play.length;
        if (captureRange)
        {
            const double least = 0.;
            const auto bound = [&](const char *label, double &value) {
                ImGui::PushID(label);
                ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * .5f);
                ImGui::DragScalar("##time", ImGuiDataType_Double, &value, .01f, &least, &play.length, "%.3f s",
                                  ImGuiSliderFlags_AlwaysClamp);
                ImGui::SameLine();
                if (ImGui::Button(label))
                    value = play.time;
                if (std::string_view(label) == "Set start") RSR_TUT_TARGET("nativerui.live.set_start");
                if (std::string_view(label) == "Set end") RSR_TUT_TARGET("nativerui.live.set_end");
                tip("Use the playhead.");
                ImGui::PopID();
            };
            bound("Set start", captureFrom);
            bound("Set end", captureTo);
        }
        if (rui_primary_button("Capture..."))
            begin_video();
        RSR_TUT_TARGET("nativerui.live.capture_start");
        ImGui::EndDisabled();
        if (capture)
        {
            const auto first = std::llround(captureFrom * play.rate), last = capture_end();
            ImGui::ProgressBar(float(captureFrame - first + 1) / float(std::max(1ll, last - first + 1)));
            if (rui_button("Cancel capture"))
                capture->cancel();
        }
    }

    // ------------------------------------------------------------ canvas

    void canvas(ID3D11Device *device, ImVec2 size)
    {
        const auto low = ImGui::GetCursorScreenPos();
        const ImVec2 high{low.x + size.x, low.y + size.y};
        ImGui::InvisibleButton("stage", size,
                               ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonMiddle);
        const bool hovered = ImGui::IsItemHovered(), active = ImGui::IsItemActive();
        ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);
        auto *painter = ImGui::GetWindowDrawList();
        // The stage's colour continues to the edge of the pane.
        painter->AddRectFilled(low, high,
                               background == 1
                                   ? ImGui::ColorConvertFloat4ToU32({colour[0], colour[1], colour[2], 1.f})
                                   : rsr::ui::tok().bg);
        if (!target.view || natural().x <= 0.f)
        {
            std::string message = items.empty() ? "Open a game RUI, then add it to the stage." : "Preparing the RUI...";
            for (const auto &item : items)
                if (!item->preview.error.empty() || !item->error.empty())
                    message = item->name + ": " + (item->error.empty() ? item->preview.error : item->error);
            const auto extent = ImGui::CalcTextSize(message.c_str(), nullptr, false, size.x * .8f);
            painter->AddText(nullptr, 0.f, {low.x + (size.x - extent.x) * .5f, low.y + (size.y - extent.y) * .5f},
                             rsr::ui::tok().dim, message.c_str(), nullptr, size.x * .8f);
            return;
        }
        const ImVec2 stage{float(target.width), float(target.height)};
        const auto &io = ImGui::GetIO();
        const auto [wantLow, wantHigh] =
            wholeStage ? std::pair{ImVec2{0.f, 0.f}, ImVec2{1.f, 1.f}} : content.area();
        if (!native_rui_preview::ContentBounds::valid(frameLow, frameHigh))
        {
            if (wholeStage || content.any())
            {
                frameLow = wantLow;
                frameHigh = wantHigh;
            }
        }
        else if ((wholeStage || content.any()) && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) // the view holds still while something is dragged
        {
            const float ease = 1.f - std::exp(-io.DeltaTime * 14.f);
            const auto settle = [&](float &value, float want) {
                value += (want - value) * ease;
                if (std::abs(want - value) < 1e-4f) // stop, so a still frame is not drawn again
                    value = want;
            };
            settle(frameLow.x, wantLow.x);
            settle(frameLow.y, wantLow.y);
            settle(frameHigh.x, wantHigh.x);
            settle(frameHigh.y, wantHigh.y);
        }
        const bool measured = native_rui_preview::ContentBounds::valid(frameLow, frameHigh);
        const ImVec2 least = measured ? frameLow : ImVec2{0.f, 0.f}, most = measured ? frameHigh : ImVec2{1.f, 1.f};
        const float margin = wholeStage ? 0.f : rsr::ui::met().space_m;
        const float fit = std::min(std::max(1.f, size.x - margin * 2.f) / ((most.x - least.x) * stage.x),
                                   std::max(1.f, size.y - margin * 2.f) / ((most.y - least.y) * stage.y));
        const ImVec2 framed{(.5f - (least.x + most.x) * .5f) * stage.x * fit,
                            (.5f - (least.y + most.y) * .5f) * stage.y * fit};
        const float before = zoom > 0.f ? zoom : fit;
        const auto hold = [&] { // take over the framed view as a free one
            if (zoom <= 0.f)
            {
                zoom = fit;
                pan = framed;
            }
        };
        if (hovered && io.MouseWheel != 0.f)
        {
            const float factor = std::pow(1.1f, io.MouseWheel);
            hold();
            zoom = before * factor;
            const ImVec2 at{io.MousePos.x - low.x - size.x * .5f - pan.x, io.MousePos.y - low.y - size.y * .5f - pan.y};
            pan.x += at.x * (1.f - factor);
            pan.y += at.y * (1.f - factor);
        }
        const float scale = zoom > 0.f ? zoom : fit;
        if (active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle, 0.f))
        {
            hold();
            pan.x += io.MouseDelta.x;
            pan.y += io.MouseDelta.y;
        }
        else if (active && ImGui::IsMouseDown(ImGuiMouseButton_Left) && !capture)
        {
            if (view != 0)
            {
                yaw -= io.MouseDelta.x * .4f;
                pitch = std::clamp(pitch + io.MouseDelta.y * .4f, -90.f, 90.f);
            }
            else if (auto *item = current(); item && ImGui::IsMouseDragging(ImGuiMouseButton_Left))
            {
                item->offset.x += io.MouseDelta.x / (stage.x * scale);
                item->offset.y += io.MouseDelta.y / (stage.y * scale);
            }
        }
        // Whole pixel origin: at 100% every stage pixel is one screen pixel.
        const ImVec2 shift = zoom > 0.f ? pan : framed;
        const ImVec2 origin{std::round(low.x + (size.x - stage.x * scale) * .5f + shift.x),
                            std::round(low.y + (size.y - stage.y * scale) * .5f + shift.y)};
        const ImVec2 end{origin.x + stage.x * scale, origin.y + stage.y * scale};
        painter->PushClipRect(low, high, true);
        const auto *image = &reference.texture;
        auto *view_ = compare ? image->GetSRV() : nullptr;
        native_rui_preview::StagePresenter::Parameters difference;
        ImVec2 from{}, to{};
        if (view_)
        {
            // The image keeps its own shape and is centred on the stage.
            const float cover = std::min(stage.x / image->width, stage.y / image->height) * referenceScale * scale;
            const ImVec2 half{image->width * cover * .5f, image->height * cover * .5f};
            const ImVec2 middle{(origin.x + end.x) * .5f + referenceOffset.x * stage.x * scale,
                                (origin.y + end.y) * .5f + referenceOffset.y * stage.y * scale};
            from = {middle.x - half.x, middle.y - half.y};
            to = {middle.x + half.x, middle.y + half.y};
            difference.difference = compareMode == 3 ? 1.f : 0.f;
            difference.gain = gain;
        }
        if (!presenter)
            presenter = std::make_unique<native_rui_preview::StagePresenter>(device);
        // Drawn at the size it is shown, never enlarged: only a capture shows the stage's own pixels.
        const auto *shown = &target;
        ImVec2 corner = origin, opposite = end;
        if (!capture && scale != 1.f)
        {
            corner = {std::floor(low.x), std::floor(low.y)};
            opposite = {std::ceil(high.x), std::ceil(high.y)};
            const ImRect region{{corner.x - origin.x, corner.y - origin.y},
                                {opposite.x - origin.x, opposite.y - origin.y}};
            std::ostringstream key;
            key << std::hexfloat << drawn << ' ' << region.Min.x << ' ' << region.Min.y << ' ' << region.Max.x << ' '
                << region.Max.y << ' ' << scale;
            if (key.str() != screenDrawn || !screen.view)
            {
                compose_target(device, screen, {stage.x * scale, stage.y * scale}, region);
                screenDrawn = key.str();
            }
            shown = &screen;
        }
        const ImVec2 cover{opposite.x - corner.x, opposite.y - corner.y};
        if (view_)
            difference.referenceRect = {(from.x - corner.x) / cover.x, (from.y - corner.y) / cover.y,
                                        (to.x - from.x) / cover.x, (to.y - from.y) / cover.y};
        painter->PushClipRect(origin, end, true);
        presenter->draw(*painter, *shown, corner, opposite, view_, difference);
        painter->PopClipRect();
        if (view_ && compareMode != 3)
        {
            const auto texture = reinterpret_cast<ImTextureID>(view_);
            if (compareMode == 0)
                painter->AddImage(texture, from, to, {0, 0}, {1, 1},
                                  ImGui::ColorConvertFloat4ToU32({1.f, 1.f, 1.f, opacity}));
            else if (compareMode == 2 && std::fmod(ImGui::GetTime(), 1.) < .5)
                painter->AddImage(texture, from, to);
            else if (compareMode == 1)
            {
                const float split = std::lerp(origin.x, end.x, wipe);
                painter->PushClipRect({split, low.y}, high, true);
                painter->AddImage(texture, from, to);
                painter->PopClipRect();
                painter->AddLine({split, origin.y}, {split, end.y}, rsr::ui::brand_tok().orange, 2.f);
            }
        }
        painter->AddRect(origin, end, rsr::ui::tok().line);
        painter->PopClipRect();
    }

    std::vector<native_rui_preview::PlaybackMark> marks()
    {
        std::vector<native_rui_preview::PlaybackMark> out;
        if (const auto *item = current())
        {
            for (const auto &trigger : item->triggers)
                out.push_back({trigger.time, trigger.label, rsr::ui::tok().accent});
            for (const auto &argument : item->arguments)
                if (argument.kind == 9 && argument.value != argument.initial && !argument.assumed)
                    out.push_back({std::get<double>(argument.value) - clock, argument.name,
                                   rsr::ui::brand_tok().stage[2]});
        }
        return out;
    }

    void draw(ID3D11Device *device, const std::string &python, J &open, bool &openDirty, const std::string &openPath,
              const native_rui_preview::PackageSnapshot &packages, const RuiPreviewInputs &chosen)
    {
        const bool canAdd = is_native_rui_project(open) && !openPath.empty() && !capture;
        // The stage shows the open RUI. One that was kept stays beside it.
        if (canAdd && (items.empty() || openPath != followedPath))
        {
            std::erase_if(items, [&](const auto &item) { return item->follows && item->path != openPath; });
            const auto there = std::find_if(items.begin(), items.end(),
                                            [&](const auto &item) { return item->path == openPath; });
            if (there == items.end())
            {
                add(open, openPath, packages, device, python);
                items.back()->follows = true;
            }
            else
                selected = (*there)->id;
            followedPath = openPath;
            reset_framing();
        }
        // The first copy of the open RUI shares its placement with Edit; more copies are placed on their own.
        RuiStageItem *linked = nullptr;
        for (auto &item : items)
            if (is_native_rui_project(open) && item->path == openPath)
            {
                const auto *here = placement(*item), *there = native_rui_preview::field(open, "script_placement");
                if (bool(here) != bool(there) || (here && *here != *there))
                    copy_placement(open, item->project);
                linked = item.get();
                auto &files = linked->inputs;
                if (files.children != chosen.children || files.sceneFiles != chosen.sceneFiles ||
                    files.targets != chosen.targets || files.packages != chosen.packages ||
                    files.renderTargetFiles != chosen.renderTargetFiles)
                {
                    files.children = chosen.children;
                    files.sceneFiles = chosen.sceneFiles;
                    files.targets = chosen.targets;
                    files.packages = chosen.packages;
                    files.renderTargetFiles = chosen.renderTargetFiles;
                    ++linked->filesRevision;
                    composedKey.clear();
                    wantedKey.clear();
                }
                break;
            }

        capture_step(device);
        feed_from_game(python);
        evaluate(python);
        if (!capture)
        {
            // Playback waits for a frame that is still being simulated instead of skipping it.
            const auto resume = play;
            play.advance(ImGui::GetIO().DeltaTime, true);
            if (play.playing && !ready(play.frame()))
                play = resume;
        }
        compose(device, python);
        bool stageReady = false;
        try
        {
            stageReady = render(device);
        }
        catch (const std::exception &cause)
        {
            status = cause.what();
            width = height = 0;
        }

        const auto &m = rsr::ui::met();
        const auto stageMarks = marks();
        const float transport = [&] {
            const float middle = ImGui::GetContentRegionAvail().x - sides.left - sides.right - ImGui::GetStyle().ItemSpacing.x;
            return native_rui_preview::playback_timeline_height(std::max(1.f, middle), play, !stageMarks.empty(), true);
        }();
        const auto room = ImGui::GetContentRegionAvail();
        const float canvasHeight = std::max(1.f, room.y - transport);
        const bool framed = native_rui_preview::ContentBounds::valid(frameLow, frameHigh);
        const ImVec2 span = framed ? ImVec2{frameHigh.x - frameLow.x, frameHigh.y - frameLow.y} : ImVec2{1.f, 1.f};
        sides.fit("nativerui.live", room, canvasHeight,
                  stageReady ? span.x * float(target.width) / (span.y * float(target.height)) : room.x / canvasHeight);

        // Left: the stage. Right: the selected RUI.
        const float s = rui_look::sc();
        rui_look::ground({sides.left, 0}, true);
        std::optional<rui_look::Panel> look(std::in_place, true);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * s, 12 * s});
        ImGui::BeginChild("live-stage", {sides.left, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        RSR_TUT_TARGET_WINDOW("nativerui.live.stage");
        sides.hold();
        // Buttons share the row; they take another row only when their names do not fit.
        const auto buttons = [&](std::initializer_list<std::pair<const char *, const char *>> names) {
            const float gap = m.space_s, padding = ImGui::GetStyle().FramePadding.x * 2.f;
            const float avail = ImGui::GetContentRegionAvail().x;
            const int count = int(names.size());
            float widest = 0.f, all = gap * float(count - 1);
            for (const auto &[name, help] : names)
            {
                const float needed = ImGui::CalcTextSize(name).x + padding;
                widest = std::max(widest, needed);
                all += needed;
            }
            const bool oneRow = all <= avail;
            const int columns = oneRow ? count : std::clamp(int((avail + gap) / (widest + gap)), 1, count);
            const float equal = std::floor((avail - gap * float(columns - 1)) / float(columns));
            int pressed = -1, index = 0;
            for (const auto &[name, help] : names)
            {
                if (index % columns)
                    ImGui::SameLine(0, gap);
                const float width = oneRow && equal < widest ? ImGui::CalcTextSize(name).x + padding +
                                                                   std::floor((avail - all) / float(count))
                                                             : equal;
                if (rui_button(name, {width, 0}))
                    pressed = index;
                RSR_TUT_CONTROL_N("nativerui.live.frame.", name);
                tip(help);
                ++index;
            }
            return pressed;
        };
        const char *views[] = {"Screen", "Layers", "World"};
        const char *viewHelp[] = {"All RUIs composited in the engine's draw order.",
                                  "Every render job lifted apart. Drag to orbit, wheel to zoom.",
                                  "Every RUI on its own surface in the world. Drag to orbit, wheel to zoom."};
        if (rsr::ui::segmented("stage-view", &view, views, 3, nullptr, viewHelp))
            reset_framing();
        const int framing = buttons({{"Fit RUI", "Fill the preview with what the RUI draws."},
                                     {"Whole stage", "Show the full screen area with the RUI in its place."},
                                     {"100%", "1 stage pixel is 1 screen pixel."}});
        if (framing == 0 || framing == 1)
        {
            wholeStage = framing == 1;
            reset_framing();
        }
        else if (framing == 2)
        {
            zoom = 1.f;
            const auto [low, high] = content.area();
            pan = wholeStage ? ImVec2{}
                             : ImVec2{(.5f - (low.x + high.x) * .5f) * float(target.width),
                                      (.5f - (low.y + high.y) * .5f) * float(target.height)};
        }
        if (view != 0)
        {
            if (buttons({{"Front", "Look straight at the RUI."}}) == 0)
            {
                yaw = pitch = 0.f;
                reset_framing();
            }
            if (view == 1)
            {
                const float least = 0.f;
                const float field = ImGui::CalcTextSize("0.000").x + ImGui::GetStyle().FramePadding.x * 4.f;
                ImGui::SetNextItemWidth(field);
                ImGui::DragScalar("RUI gap", ImGuiDataType_Float, &itemGap, .002f, &least, nullptr, "%.3f");
                RSR_TUT_TARGET("nativerui.live.rui_gap");
                const float next = ImGui::GetStyle().ItemSpacing.x + field + ImGui::GetStyle().ItemInnerSpacing.x +
                                   ImGui::CalcTextSize("Layer gap").x;
                if (ImGui::GetItemRectMax().x + next <= ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x)
                    ImGui::SameLine();
                ImGui::SetNextItemWidth(field);
                ImGui::DragScalar("Layer gap", ImGuiDataType_Float, &layerGap, .001f, &least, nullptr, "%.3f");
                RSR_TUT_TARGET("nativerui.live.layer_gap");
            }
        }
        rui_look::heading("On the stage");
        int removed = -1;
        for (auto &item : items)
        {
            ImGui::PushID(item->id);
            ImGui::BeginDisabled(capture != nullptr);
            const bool chosen = item->id == selected;
            const auto row = rui_look::row("##item", 56, 12, chosen);
            if (row.pressed)
                selected = item->id;
            tip(item->path.c_str());
            rui_look::row_names(row, 48, 48, item->name, std::to_string(item->preview.layers.size()) + " jobs", chosen);
            if (rui_look::row_icon("visible", row, (row.b.x - row.a.x) / s - 8,
                                   item->visible ? rsr::ui::Icon::Eye : rsr::ui::Icon::EyeOff, chosen))
                item->visible = !item->visible;
            tip(item->visible ? "Hide" : "Show");
            if (rui_look::row_icon("remove", row, 44, rsr::ui::Icon::Close, chosen))
                removed = item->id;
            tip("Remove from the stage");
            rui_look::advance(row.a, {row.b.x - row.a.x, row.b.y - row.a.y});
            ImGui::EndDisabled();
            const auto &problem = !item->error.empty() ? item->error : item->preview.error;
            if (!problem.empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, rsr::ui::tok().warn);
                ImGui::TextWrapped("%s", problem.c_str());
                ImGui::PopStyleColor();
                if (!item->error.empty() && rui_button("Try again"))
                    item->changed = true;
            }
            else if (item->live)
            {
                const auto *bindings = native_rui_preview::field(*item->live, "preview_bindings");
                const auto *hidden = bindings ? native_rui_preview::field(*bindings, "hidden") : nullptr;
                if (hidden && hidden->IsBool() && hidden->GetBool())
                    ImGui::TextWrapped("The game is hiding this RUI right now.");
                else
                    ImGui::TextDisabled("Live from the game");
            }
            else if (item->running && (item->fresh || !item->frames.contains(play.frame())))
                ImGui::TextDisabled("Simulating %zu of %lld frames", item->frames.size(), item->asked + 1);
            else if (!item->frames.empty() && !item->replayed)
                ImGui::TextWrapped("This frame could not be simulated. It shows the still values.");
            else if (item->approximate)
                ImGui::TextWrapped("A text or bounds measurement in this frame is approximate.");
            else if (item->hidden || (!item->draws && !item->frames.empty()))
                hidden_note(*item);
            const auto needs = [&](int type) {
                return std::any_of(item->preview.layers.begin(), item->preview.layers.end(), [&](const auto &layer) {
                    return int(layer.type) == type && !layer.ready && layer.children.empty();
                });
            };
            if (needs(3))
                ImGui::TextWrapped("The game supplies this RUI's movie. Choose a file for its job in Edit.");
            if (needs(5))
                ImGui::TextWrapped("The game supplies a nested RUI. Attach one to its job in Edit.");
            ImGui::PopID();
        }
        ImGui::BeginDisabled(!canAdd);
        if (linked && linked->follows)
        {
            if (rui_button("Keep on stage"))
                linked->follows = false;
            RSR_TUT_TARGET("nativerui.live.keep");
            tip("Keep this RUI here when you open another one, to show them together.");
        }
        else
        {
            if (rui_button("Add open RUI"))
                add(open, openPath, packages, device, python);
            RSR_TUT_TARGET("nativerui.live.add");
            tip("Put another copy of the open RUI on the stage, with its unsaved values.");
        }
        ImGui::EndDisabled();
        if (removed >= 0)
            remove(removed);
        ImGui::BeginDisabled(capture != nullptr);
        game_panel();
        stage_panel();
        ImGui::EndDisabled();
        ImGui::EndChild();
        look.reset();

        ImGui::SameLine(0, 0);
        sides.divider(true, room.y);
        ImGui::SameLine(0, 0);
        ImGui::BeginChild("live-canvas", {std::max(1.f, ImGui::GetContentRegionAvail().x - sides.right -
                                                            ImGui::GetStyle().ItemSpacing.x),
                                          0});
        RSR_TUT_TARGET_WINDOW("nativerui.live.canvas");
        const auto middle = ImGui::GetContentRegionAvail();
        canvas(device, {std::max(1.f, middle.x),
                        std::max(1.f, middle.y - native_rui_preview::playback_timeline_height(
                                                     std::max(1.f, middle.x), play, !stageMarks.empty(), true))});
        ImGui::BeginDisabled(!stageReady || capture != nullptr);
        if (stageReady && !capture && rsr::keys::pressed("rui.play_pause") && !ImGui::IsAnyItemActive() &&
            !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
            play.toggle(play.playing && play.reverse);
        const double rate = play.rate, length = play.length;
        const auto bench = native_rui_preview::playback_timeline(play, stageMarks, true);
        RSR_TUT_TARGET_RECT("nativerui.live.timeline", bench.low,
                            ImVec2(bench.high.x, ImGui::GetWindowPos().y + ImGui::GetWindowHeight()));
        if (play.rate != rate)
            restart();
        if (play.length < length)
            play.time = std::min(play.time, play.length);
        else // stepping past the end extends the timeline
            play.length = std::max(play.length, play.time);
        ImGui::EndDisabled();
        ImGui::EndChild();

        ImGui::SameLine(0, 0);
        sides.divider(false, room.y);
        ImGui::SameLine(0, 0);
        rui_look::ground({0, 0}, false);
        look.emplace(false);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * s, 8 * s});
        ImGui::BeginChild("live-side", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        RSR_TUT_TARGET_WINDOW("nativerui.live.side");
        sides.hold();
        ImGui::BeginDisabled(capture != nullptr);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase);
        const ImVec2 tabPadding{14 * s, 12 * s};
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, tabPadding);
        ImGui::PushStyleColor(ImGuiCol_Tab, 0);
        ImGui::PushStyleColor(ImGuiCol_TabHovered, rui_look::kToolHover);
        ImGui::PushStyleColor(ImGuiCol_TabSelected, rui_look::rgb(0x474c56));
        ImGui::PushStyleColor(ImGuiCol_TabSelectedOverline, 0);
        const bool tabs = ImGui::BeginTabBar("live-tabs");
        ImGui::PopStyleVar();
        if (tabs)
        {
            const auto tab = [&](const char *label, const auto &body) {
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, tabPadding);
                const bool open = ImGui::BeginTabItem(label, nullptr, tutorialTab == label ? ImGuiTabItemFlags_SetSelected : 0);
                ImGui::PopStyleVar();
                RSR_TUT_CONTROL_N("nativerui.live.tab.", label);
                if (!open)
                    return;
                const ImVec2 low = ImGui::GetItemRectMin(), high = ImGui::GetItemRectMax();
                rui_look::fill({low.x, high.y - 3 * s}, high, rui_look::kCyan);
                ImGui::BeginChild("body", {0, 0});
                body();
                ImGui::EndChild();
                ImGui::EndTabItem();
            };
            auto *item = current();
            tab("Values", [&] {
                if (item)
                    values(*item);
            });
            tab("Place", [&] {
                if (item)
                    placement_panel(*item, item == linked ? &open : nullptr, openDirty);
            });
            tab("Compare", [&] { compare_panel(device); });
            if (capture)
                ImGui::EndDisabled();
            tab("Capture", [&] {
                capture_panel(device);
                if (!status.empty())
                    ImGui::TextWrapped("%s", status.c_str());
            });
            if (capture)
                ImGui::BeginDisabled(true);
            ImGui::EndTabBar();
            tutorialTab.clear();
        }
        ImGui::PopStyleColor(4);
        ImGui::PopFont();
        ImGui::EndDisabled();
        ImGui::EndChild();
    }
};

#include "universal_rui_start.inl"

constexpr const char *kRuiBegin = "Add a layer to begin"; // the status until something happens

namespace interact
{
bool is_document(const J &doc);              // a use prompt document (*.rutinteract.json)
void open_document(State &s, fs::path file); // shows it on the Prompts tab
} // namespace interact

/* The tabs of ReInterface. Widget and Game RUI are modes of the page below, Prompts is a page of its own
   (prompts/prompts_ui.inl), so the pages hand the choice over here. */
struct RuiTab
{
    const char *label;
    int mode; // View::mode, or kRuiPrompts
    const char *help;
};
constexpr int kRuiPrompts = -2;
constexpr RuiTab kRuiTabs[] = {{"Widget", 0, "Build a standalone widget: layers, arguments and animation."},
                               {"Game RUI", 2, "Edit a RUI of a game and add images to it."},
                               {"Prompts", kRuiPrompts, "Make objects that players can use: press, hold or alternate."}};
int ruiTabRequest = -1; // the mode another page asked for

float rui_tabs_width()
{
    float width = 4 * rui_look::sc();
    for (const auto &tab : kRuiTabs)
        width += rui_look::icon_text_width(rsr::ui::Icon::None, tab.label, true);
    return width;
}
/* Draws the tabs and returns the mode that was clicked, or -1. `right` gets the right edge. */
int rui_tabs(ImVec2 at, int current, float &right)
{
    const float s1 = rui_look::sc();
    int clicked = -1;
    rui_look::fill(at, {at.x + rui_tabs_width(), at.y + 36 * s1}, rui_look::kTrack, 6 * s1);
    float x = at.x + 2 * s1;
    for (const auto &tab : kRuiTabs)
    {
        const float w = rui_look::icon_text_width(rsr::ui::Icon::None, tab.label, true);
        if (rui_look::tool(tab.label, rsr::ui::Icon::None, tab.label, {x, at.y + 2 * s1},
                           current == tab.mode ? rui_look::kOn : rui_look::kFlat, w, 32))
            clicked = tab.mode;
        RSR_TUT_CONTROL_N("reinterface.mode.", tab.label);
        tip(tab.help);
        x += w;
    }
    right = x;
    return clicked;
}

/* The open widget and Game RUI live in rui_tool_layout, which hands out their close questions. */
std::function<bool(HWND)> ruiWidgetClose, ruiNativeClose;
bool rui_widget_confirm_close(HWND owner)
{
    return !ruiWidgetClose || ruiWidgetClose(owner);
}
bool rui_native_confirm_close(HWND owner)
{
    return !ruiNativeClose || ruiNativeClose(owner);
}
void rui_tool_layout(State &s, ID3D11Device *device)
{
    struct View
    {
        J project, preview, overrides, nativeProject, nativeBundle, nativeWidgets;
        NativeRuiPreview nativePreview;
        NativeRuiImageEditor nativeImages;
        RuiPreviewInputs nativeInputs;
        native_rui_preview::PackageSnapshot nativePackages;
        std::shared_ptr<native_rui_preview::PreviewTree> previewTree;
        std::map<std::string, int> linkedCounterSamples;
        bool linkCounters = true;
        bool captureWidget = false; // --ui-capture: a Browse RPAK Widgets result picks its widget itself
        int nativeJobSelection = -1;
        unsigned imageOffset = 0;
        std::string nativeImagePath, nativeImageError;
        std::map<std::string, fs::path> ownPictures; // chosen in this run: name in the game, copy of the file
        fs::path nativeSaved;                        // the folder of the last save
        std::future<NativeRuiPreview> nativePreviewLoad;
        std::optional<bool> queuedNativePreview;
        bool queuedKeepPreview = false;
        std::future<std::string> nativeDecompileLoad;
        std::map<fs::path, RuiImageLayer> images;
        std::future<std::string> imageExport;
        std::string nativePath;
        std::string widgetFilter;
        std::map<std::string, std::string> fields;
        std::string path,
            status = kRuiBegin,
            inspector = "No report yet.";
        std::string candidate, savePath, modal, pendingPath, inspectorAction;
        std::string openPath, openText, openFrom; // the widget being opened, and the one that was open then
        bool opening = false;                     // the running check is for openText
        std::string checkedWidget;                // the widget before the edits that are not checked yet
        bool checkedDirty = false;
        int unchecked = 0;        // edits since then
        bool keepFields = false;  // a refused edit stays in the properties, so that it can be corrected
        bool fieldTyped = false;  // a property is being typed and is not an edit yet
        bool askDiscard = false;
        int mode = 0; // 0 Widget, 1 Tools, 2 Game RUI
        bool applyNow = false, requestImageExport = false, openSquirrel = false;
        std::string panelKey, nativeRequest;
        // Widget undo history: whole-project snapshots taken whenever an edit settles.
        std::vector<std::string> undoStack, redoStack;
        std::string historyCurrent, historyPath;
        bool historyRestoring = false;
        int historyRequest = 0;
        // Layer multi-selection; `layer` stays the primary (properties panel, handles).
        std::set<int> selection;
        bool collapseOnRelease = false;
        std::optional<ImVec2> spawnAt;
        ImVec2 canvasMenuAt{};
        bool pasteRequest = false;
        bool deleteRequest = false; // the trash button of the properties panel
        std::string sentWidget, savedNative; // the texts a running save writes and the last Save project wrote
        bool saveRequest = false; // Yes was answered when RUT was closed
        bool closeSaved = false;  // and that save wrote the widget as it is
        bool savedThen = false;   // Save was answered to "Unsaved project": the waiting New or Open follows the save
        bool nativeHasImageInputs = false, openReport = false;
        int layer = -1, argument = -1, edit = -1, lastPage = -1, selectTab = -1, discardAction = 0;
        size_t awaiting = 0;
        int dragLayer = -1;
        ImVec2 dragOffset{}, dragSize{}, canvasOrigin{}, canvasEnd{};
        ImRect canvasPane; // visible part of the canvas
        bool canvasWhole = true; // a new widget opens on its whole canvas, a project on its layers
        native_rui_preview::ContentBounds canvasContent;
        std::string canvasContentKey, canvasLayersKey;
        float canvasScale = 0;
        bool alignmentSnapping = true;
        native_rui_preview::Playback playback; // widget timeline
        RuiStage stage;                        // game RUIs playing live
        int nativeView = 0;                    // 0 Edit, 1 Live
        int openFor = -1;                      // the view the next decompiled RUI opens in, or -1 for the usual one
        bool begun = false;                    // a new widget was asked for, so the start page is done
        bool openTools = false;                // the start page asked for the Tools menu
        rui_start::Pictures startPictures;
        int dragHandle = -1;
        float dragScale = 1.f, dragRotation = 0.f, dragStartAngle = 0.f, dragAngle = 0.f;
        ImVec2 dragPivot{};
        bool dragPending = false, nativeAutomatic = false, nativeFieldsDirty = false;
        bool nativeSelectPreview = false, openWidgets = false;
        std::vector<RuiWidgetRow> widgetRows;                       // every RUI of the installed games
        std::future<std::vector<RuiWidgetRow>> widgetLoad;
        std::optional<std::uint64_t> widgetRowsVersion;             // the read of the index the rows are from
        std::string widgetPackage, widgetError;                     // the 1 package listed instead, if any
        bool dirty = false, nativeJob = false, saving = false;
        bool previewDeferred = false; // the preview is older than the widget or its argument values
        // Preview-only motion compiled from each layer's bindings with the current argument values.
        // Never copied into `project`, so it is never saved.
        J liveMotion;
        std::string liveMotionKey;
        std::vector<std::string> liveMotionErrors;
        View()
        {
            project.Parse(kRuiUntitledProject);
            overrides.SetObject();
            preview.SetObject();
        }
    };
    static View v;
    const auto session = rsr::workspace_root() / "projects" / ("rui-native-" + std::to_string(GetCurrentProcessId()));
    const auto scratch = session / "preview-project.json", overridePath = session / "preview-values.json";
    auto text = [](const V &object, const char *key) {
        if (!object.IsObject() || !object.HasMember(key))
            return std::string();
        return object[key].IsString() ? std::string(object[key].GetString()) : json(object[key]);
    };
    auto setText = [](V &object, const char *key, const std::string &value, J::AllocatorType &allocator) {
        if (object.HasMember(key))
            object[key].SetString(value.c_str(), allocator);
        else
            object.AddMember(V(key, allocator), V(value.c_str(), allocator), allocator);
    };
    // Checks the widget and draws it anew. While another job runs, the newest widget is drawn after it.
    auto requestPreview = [&] {
        if (s.running || !s.queue.empty() || v.awaiting)
        {
            v.previewDeferred = true;
            return;
        }
        v.opening = !v.openText.empty();
        if (!v.opening)
            v.previewDeferred = false;
        v.candidate = v.opening ? v.openText : json(v.project);
        write(scratch, v.candidate);
        write(overridePath, v.opening ? "{}" : json(v.overrides));
        v.nativeJob = false;
        v.awaiting = s.completed.load() + 1;
        // Previews operate on temporary drafts and should open even when the shared project is unavailable.
        enqueue(s,
                {"rui-project", "preview", "--input", path_text(scratch, false), "--values",
                 path_text(overridePath, false)},
                false);
        v.status = "Validating project and refreshing preview...";
    };
    // An edit is part of the widget at once, whatever runs. The check that follows can only refuse it.
    auto beforeEdit = [&] {
        if (!v.unchecked)
        {
            v.checkedWidget = json(v.project);
            v.checkedDirty = v.dirty;
        }
        ++v.unchecked;
        v.dirty = true;
    };
    auto editWidget = [&](const std::string &edited) {
        beforeEdit();
        v.project.Parse(edited.c_str());
        requestPreview();
    };
    // An edit that is always valid and that the canvas shows by itself. It is checked with the ones before it.
    auto directEdit = [&] {
        if (v.unchecked)
        {
            ++v.unchecked;
            v.previewDeferred = true;
        }
        v.dirty = true;
    };
    // Takes what the check made of the widget, unless it was edited meanwhile.
    auto takeChecked = [&](const J &checked, const std::string &sent) {
        if (json(v.project) != sent)
        {
            v.previewDeferred = true;
            return false;
        }
        v.project.CopyFrom(checked, v.project.GetAllocator());
        v.project.RemoveMember("preview_layers");
        v.unchecked = 0;
        return true;
    };
    auto reloadNative = [&](bool captureLive = false, bool keepPreview = false) {
        if (!keepPreview)
            v.nativePreview.loading = true;
        if (v.nativePreviewLoad.valid())
        {
            v.queuedKeepPreview = keepPreview && (!v.queuedNativePreview || v.queuedKeepPreview);
            v.queuedNativePreview = v.queuedNativePreview.value_or(false) || captureLive;
            return;
        }
        const auto manifest = json(v.nativeProject);
        Microsoft::WRL::ComPtr<ID3D11Device> previewDevice = device;
        if (!keepPreview || !v.previewTree || v.nativePackages != s.ruiPackages)
            v.previewTree = std::make_shared<native_rui_preview::PreviewTree>(s.ruiPackages, device, s.python);
        v.nativePackages = s.ruiPackages;
        v.nativeInputs.linkCounters = v.linkCounters;
        v.nativeInputs.counterSamples = v.linkCounters ? v.linkedCounterSamples : std::map<std::string, int>{};
        v.nativePreviewLoad = std::async(
            std::launch::async,
            [manifest, path = v.nativePath, previewDevice, python = s.python, packages = v.nativePackages,
             inputs = v.nativeInputs, captureLive, capturePlane = v.nativePreview.capturePlane, tree = v.previewTree,
             pipeline = keepPreview ? v.nativePreview.pipeline : nullptr,
             additive = v.nativePreview.additiveBlendOverride, fit = v.nativePreview.fitVisibleJobs,
             desaturate = v.nativePreview.desaturate]() mutable {
                return rsr::job_log::run("reinterface", "preview of " + path, nullptr, [&] {
                J project;
                project.Parse(manifest.c_str());
                const auto notice =
                    captureLive ? native_rui_preview::capture_live_state(path, python, project, inputs) : std::string{};
                auto preview = load_native_rui_preview(project, path, previewDevice.Get(), packages, inputs, python,
                                                       tree, pipeline);
                if (!notice.empty() && preview.liveNotice.empty())
                    preview.liveNotice = notice;
                preview.capturePlane = capturePlane;
                if (additive)
                    preview.additiveBlend = *additive;
                preview.additiveBlendOverride = additive;
                preview.fitVisibleJobs = fit;
                preview.desaturate = desaturate;
                return preview;
                });
            });
    };
    // The lambdas from here to openNative only use the static view: closing RUT runs them outside this function.
    static const auto saveNative = [] {
        const auto parent = pick(true);
        if (parent.empty())
            return false;
        try
        {
            const auto saved = save_rui_decompile(v.nativeProject, v.nativePath, path_utf8(parent), v.nativeImages);
            v.nativeImages.dirty = false;
            v.savedNative = json(v.nativeProject);
            v.nativeSaved = saved;
            v.status = "Saved to " + path_text(saved, false);
            return true;
        }
        catch (const std::exception &cause)
        {
            v.status = cause.what();
            return false;
        }
    };
    static const auto nativeUnsaved = [] {
        return is_native_rui_project(v.nativeProject) &&
               (v.nativeImages.dirty || (v.nativeFieldsDirty && json(v.nativeProject) != v.savedNative)) &&
               !rsr::ui::tutorial::in_workspace(path_utf8(v.nativePath));
    };
    static const auto leaveNative = [](HWND owner) {
        if (!nativeUnsaved())
            return true;
        const int answer = rsr::dialogs::message(owner, L"The game RUI has unsaved changes. Save them first?", L"ReInterface",
                                                 MB_YESNOCANCEL | MB_ICONQUESTION);
        return answer == IDYES ? saveNative() : answer == IDNO;
    };
    if (!ruiNativeClose)
    {
        ruiNativeClose = [](HWND owner) {
            if (leaveNative(owner))
                return true;
            v.selectTab = 2;
            state().page = NativeRuiPage;
            state().workspace = true;
            return false;
        };
        ruiWidgetClose = [](HWND owner) {
            if ((!v.dirty && !v.fieldTyped) || (!v.path.empty() && rsr::ui::tutorial::in_workspace(path_utf8(v.path))))
                return true;
            const int answer = rsr::dialogs::message(owner, L"The widget has unsaved changes. Save them first?", L"ReInterface",
                                                     MB_YESNOCANCEL | MB_ICONQUESTION);
            if (answer == IDNO)
                return true;
            v.selectTab = 0;
            state().page = RuiEditorPage;
            state().workspace = true;
            if (answer != IDYES)
                return false;
            // Saving checks the widget in a job.
            v.saveRequest = true;
            v.closeSaved = false;
            return close_when_saved(owner, [] {
                return v.saveRequest || v.saving ? CloseAnswer::Waiting
                       : v.closeSaved            ? CloseAnswer::Done
                                                 : CloseAnswer::Stopped;
            });
        };
    }
    // The preview draws the user's own pictures from the packages that saving put into this folder.
    const auto showOwnPictures = [&](const fs::path &folder) {
        auto &shown = v.nativeInputs.packages;
        const auto before = shown.size();
        if (v.nativeProject.HasMember("own_pictures"))
            for (auto row = v.nativeProject["own_pictures"].MemberBegin();
                 row != v.nativeProject["own_pictures"].MemberEnd(); ++row)
            {
                auto package = folder / path_utf8(rui_own_picture_package(row->name.GetString()) + ".rpak");
                std::error_code error;
                if (fs::is_regular_file(package, error) && std::find(shown.begin(), shown.end(), package) == shown.end())
                    shown.push_back(std::move(package));
            }
        return shown.size() != before;
    };
    auto openNative = [&](const std::string &path, const V &data, bool automatic = false) {
        if (!leaveNative(GetActiveWindow()))
            return false;
        v.nativePath = path;
        v.nativeBundle.SetNull();
        v.nativeAutomatic = automatic;
        v.nativeFieldsDirty = false;
        v.nativeProject.CopyFrom(data, v.nativeProject.GetAllocator());
        v.nativeImages.load(data, path_utf8(path).parent_path());
        v.nativeInputs = {};
        if (v.nativeProject.HasMember("image_defaults"))
            for (const auto &[offset, image] :
                 native_rui_preview::indexed_strings(&v.nativeProject["image_defaults"], 65536))
                v.nativeInputs.arguments.insert_or_assign(offset, image);
        showOwnPictures(path_utf8(path).parent_path());
        v.nativePreview = {};
        v.queuedNativePreview.reset();
        v.queuedKeepPreview = false;
        v.nativeJobSelection = -1;
        reloadNative();
        v.selectTab = 2;
        if (automatic)
            v.nativeView = v.openFor < 0 ? 1 : v.openFor; // opened to be looked at, so it plays at once
        v.openFor = -1;
        return true;
    };
    auto changeNative = [&](RuiPreviewAction action) {
        using Kind = RuiPreviewAction::Kind;
        if (action.kind == Kind::Package)
        {
            auto path = path_utf8(action.value);
            if (std::find(v.nativeInputs.packages.begin(), v.nativeInputs.packages.end(), path) ==
                v.nativeInputs.packages.end())
                v.nativeInputs.packages.push_back(std::move(path));
        }
        else if (action.kind == Kind::Child)
        {
            v.nativeInputs.children.insert_or_assign(action.offset, path_utf8(action.value));
        }
        else if (action.kind == Kind::Target)
        {
            v.nativeInputs.targets.insert_or_assign(action.offset, std::move(action.value));
        }
        else if (action.kind == Kind::SceneFile)
        {
            v.nativeInputs.sceneFiles.insert_or_assign(action.offset, path_utf8(action.value));
        }
        else if (action.kind == Kind::SampleText)
        {
            if (action.value.empty())
                v.nativeInputs.sampleText.erase(action.offset);
            else
                v.nativeInputs.sampleText.insert_or_assign(action.offset, std::move(action.value));
            v.nativeJobSelection = v.nativePreview.selectedJob;
            reloadNative(false, true);
            return;
        }
        else if (action.kind == Kind::SampleNumber || action.kind == Kind::ResetSampleNumbers)
        {
            auto &numbers = v.nativeInputs.sampleNumbers;
            if (action.kind == Kind::ResetSampleNumbers)
            {
                numbers.clear();
                if (v.linkCounters)
                    for (const auto &[offset, sample] : v.nativePreview.numericSamples)
                        if (!sample.role.empty())
                            v.linkedCounterSamples.erase(sample.role);
            }
            else
            {
                if (numbers.empty())
                    for (const auto &[offset, sample] : v.nativePreview.numericSamples)
                        numbers.emplace(offset, sample.value);
                if (action.integer)
                {
                    numbers.insert_or_assign(action.offset, *action.integer);
                    const auto sample = v.nativePreview.numericSamples.find(action.offset);
                    if (v.linkCounters && sample != v.nativePreview.numericSamples.end() &&
                        !sample->second.role.empty())
                        v.linkedCounterSamples.insert_or_assign(sample->second.role, *action.integer);
                }
                else if (!action.vector.empty())
                    numbers.insert_or_assign(action.offset, std::move(action.vector));
                else
                    numbers.insert_or_assign(action.offset, action.number);
            }
            v.nativeJobSelection = v.nativePreview.selectedJob;
            reloadNative(false, true);
            return;
        }
        else if (action.kind == Kind::LinkCounters)
        {
            v.linkCounters = action.offset != 0;
            if (v.linkCounters)
            {
                for (const auto &[offset, sample] : v.nativePreview.numericSamples)
                {
                    const auto entered = v.nativeInputs.sampleNumbers.find(offset);
                    if (!sample.role.empty() && entered != v.nativeInputs.sampleNumbers.end())
                        if (const auto *count = std::get_if<int>(&entered->second))
                            v.linkedCounterSamples.insert_or_assign(sample.role, *count);
                }
            }
        }
        else if (action.kind == Kind::DummyText)
        {
            v.nativeInputs.dummyText = action.offset != 0;
        }
        else if (action.kind == Kind::DummyNumbers)
        {
            v.nativeInputs.dummyNumbers = action.offset != 0;
        }
        else if (action.kind == Kind::RenderTargetFile)
        {
            v.nativeInputs.nativeTargetCapture.erase(action.offset);
            v.nativeInputs.renderTargetCapture.erase(action.offset);
            v.nativeInputs.renderTargetFiles.insert_or_assign(action.offset, path_utf8(action.value));
        }
        else if (action.kind == Kind::RenderTargetCapture)
        {
            v.nativeInputs.nativeTargetCapture.erase(action.offset);
            v.nativeInputs.renderTargetFiles.erase(action.offset);
            v.nativeInputs.renderTargetCapture.insert(action.offset);
        }
        else if (action.kind == Kind::NativeTargetCapture || action.kind == Kind::WorldFrame)
        {
            if (action.kind == Kind::NativeTargetCapture)
            {
                v.nativeInputs.renderTargetFiles.erase(action.offset);
                v.nativeInputs.renderTargetCapture.erase(action.offset);
                v.nativeInputs.nativeTargetCapture.insert_or_assign(action.offset,
                                                                    static_cast<unsigned>(action.integer.value_or(0)));
            }
            else
                v.nativeInputs.requestWorldFrame = true;
            v.nativeJobSelection = v.nativePreview.selectedJob;
            reloadNative(true);
            return;
        }
        else if (action.kind == Kind::LoadLive)
        {
            v.nativeInputs.liveState.clear();
            v.nativeInputs.liveStateFile = path_utf8(action.value);
        }
        else if (action.kind == Kind::ClearLive)
        {
            v.nativeInputs.liveState.clear();
            v.nativeInputs.liveStateFile.clear();
            v.nativeInputs.ignoreDeclaredState = true;
            v.nativeInputs.nativeTargetCapture.clear();
            v.nativeInputs.requestWorldFrame = false;
        }
        else if (action.kind == Kind::CaptureLive)
        {
            v.nativeJobSelection = v.nativePreview.selectedJob;
            reloadNative(true);
            return;
        }
        else if (action.integer)
        {
            v.nativeInputs.arguments.insert_or_assign(action.offset, *action.integer);
        }
        else
        {
            v.nativeInputs.arguments.insert_or_assign(action.offset, std::move(action.value));
        }
        v.nativeJobSelection = v.nativePreview.selectedJob;
        reloadNative();
    };
    if (v.nativePreviewLoad.valid() &&
        v.nativePreviewLoad.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        const auto queued = std::exchange(v.queuedNativePreview, std::nullopt);
        const bool keepPreview = std::exchange(v.queuedKeepPreview, false);
        try
        {
            auto preview = v.nativePreviewLoad.get();
            if (!queued || (keepPreview && !v.nativePreview.loading))
            {
                if (keepPreview)
                    preview.textOverrides = v.nativeInputs.sampleText;
                for (auto &[offset, sample] : preview.numericSamples)
                {
                    if (const auto prior = v.nativePreview.numericSamples.find(offset);
                        prior != v.nativePreview.numericSamples.end())
                        sample.kind = prior->second.kind;
                    if (keepPreview)
                    {
                        if (const auto pending = v.nativeInputs.sampleNumbers.find(offset);
                            pending != v.nativeInputs.sampleNumbers.end())
                            sample.value = pending->second;
                    }
                }
                v.nativePreview = std::move(preview);
            }
            v.nativeInputs.liveState = v.nativePreview.liveState;
            v.nativeInputs.liveStateFile = v.nativePreview.liveStateFile;
            if (v.nativeJobSelection >= 0 &&
                static_cast<std::size_t>(v.nativeJobSelection) < v.nativePreview.layers.size())
                v.nativePreview.selectedJob = v.nativeJobSelection;
        }
        catch (const std::exception &error)
        {
            v.nativePreview.loading = false;
            v.nativePreview.error = error.what();
        }
        if (queued)
            reloadNative(*queued, keepPreview);
    }
    if (!v.nativePath.empty() && !v.nativePreviewLoad.valid() && !v.nativePreview.pendingDirectories.empty() &&
        std::all_of(v.nativePreview.pendingDirectories.begin(), v.nativePreview.pendingDirectories.end(),
                    [](const auto &job) { return job.wait_for(std::chrono::seconds(0)) == std::future_status::ready; }))
    {
        v.nativePreview.pendingDirectories.clear();
        v.nativeJobSelection = v.nativePreview.selectedJob;
        reloadNative();
    }
    if (!v.nativePath.empty() && !v.nativePreviewLoad.valid() && v.nativePackages != s.ruiPackages)
    {
        v.nativeJobSelection = v.nativePreview.selectedJob;
        reloadNative();
    }
    if (v.awaiting && s.completed.load() >= v.awaiting)
    {
        v.awaiting = 0;
        if (v.dragPending)
        {
            v.dragPending = false;
            v.dragLayer = -1;
        }
        std::string raw;
        int resultCode = 0;
        {
            std::scoped_lock lock(s.mutex);
            raw = s.reports[8];
            resultCode = s.reportCodes[8];
        }
        J result;
        bool parsed = false;
        for (size_t at = 0; (at = raw.find('{', at)) != std::string::npos; ++at)
        {
            result.Parse<rapidjson::kParseStopWhenDoneFlag>(raw.c_str() + at);
            if (!result.HasParseError() && result.IsObject())
            {
                parsed = true;
                break;
            }
        }
        if (v.nativeJob)
        {
            v.inspector = parsed && resultCode == 0 ? json(result) : raw;
            v.status = "Done";
            {
                // Reports matter for inspection and batch tools; editing actions report through the status line.
                static const std::set<std::string> quiet{"bundle",    "decompile",     "list",
                                                         "recompile", "export-script", "export-callback-template"};
                if (resultCode == 0 && !quiet.count(v.inspectorAction))
                    v.openReport = true;
            }
            if (resultCode != 0)
            {
                std::string detail;
                if (parsed)
                {
                    detail = str(result, "error");
                    if (detail.empty() && result.HasMember("errors") && result["errors"].IsArray())
                    {
                        for (const auto &error : result["errors"].GetArray())
                        {
                            if (error.IsString())
                            {
                                detail = error.GetString();
                                break;
                            }
                        }
                    }
                }
                else if (const auto end = raw.find_last_not_of(" \t\r\n"); end != std::string::npos)
                {
                    const auto previous = raw.find_last_of("\r\n", end);
                    detail = raw.substr(previous == std::string::npos ? 0 : previous + 1,
                                        previous == std::string::npos ? end + 1 : end - previous);
                }
                if (detail.empty())
                    detail = "It stopped without saying why. Tools, Last report has the details.";
                v.status = "This failed: " + detail;
                if (v.inspector.empty())
                    v.inspector = v.status;
                v.selectTab = 1;
            }
            if (resultCode == 0 && v.inspectorAction == "bundle" && parsed && result.HasMember("squirrel") &&
                result["squirrel"].IsObject())
            {
                v.nativeBundle.CopyFrom(result, v.nativeBundle.GetAllocator());
                v.status = "Build ready. Click Test in game for the console commands.";
            }
            if (resultCode == 0 && v.inspectorAction == "list" && parsed && result.HasMember("widgets") &&
                result["widgets"].IsArray())
            {
                v.nativeWidgets.CopyFrom(result["widgets"], v.nativeWidgets.GetAllocator());
                v.widgetFilter.clear();
                v.widgetPackage = s.values["rui/list/path"];
                v.openWidgets = true;
                v.selectTab = 2;
            }
            if (v.inspectorAction == "decompile")
            {
                const auto path = str(result, "project");
                if (resultCode == 0)
                {
                    try
                    {
                        if (path.empty())
                            throw Error("The RUI could not be read.");
                        J control;
                        control.Parse(read(path_utf8(path)).c_str());
                        if (control.HasParseError() || !is_native_rui_project(control))
                            throw Error("The RUI could not be read.");
                        if (openNative(path, control, true))
                            v.status = "Opened. Use File, Save project to keep a copy.";
                    }
                    catch (const std::exception &cause)
                    {
                        v.status = std::string("Could not open the RUI. ") + cause.what();
                        v.selectTab = 1;
                    }
                }
            }
        }
        else if (resultCode == 0 && parsed)
        {
            if (v.saving)
            {
                v.path = v.savePath;
                v.dirty = !takeChecked(result, v.sentWidget); // it can be edited while it is saved
                v.closeSaved = !v.dirty;
                v.saving = false;
                v.savePath.clear();
                v.status = "Saved " + v.path;
            }
            else if (v.opening)
            {
                if (v.dirty && json(v.project) != v.openFrom)
                {
                    // The open widget was edited while the other one was read.
                    v.pendingPath = v.openPath;
                    v.discardAction = 2;
                    v.askDiscard = true;
                }
                else
                {
                    v.project.CopyFrom(result, v.project.GetAllocator());
                    v.project.RemoveMember("preview_layers");
                    v.preview.CopyFrom(result, v.preview.GetAllocator());
                    v.overrides.SetObject();
                    v.path = v.openPath;
                    v.canvasWhole = !v.preview["preview_layers"].IsArray() || v.preview["preview_layers"].Empty();
                    v.canvasContentKey.clear();
                    v.dirty = v.previewDeferred = false;
                    v.unchecked = 0;
                    v.layer = v.argument = -1;
                    v.images.clear();
                    v.status = "Preview updated";
                }
                v.openText.clear();
                v.openPath.clear();
            }
            else if (takeChecked(result, v.candidate))
            {
                v.preview.CopyFrom(result, v.preview.GetAllocator());
                v.status = "Preview updated";
            }
        }
        else
        {
            v.status = raw.empty() ? "Could not validate the project" : raw;
            if (v.saving)
                v.saving = false;
            else if (v.opening)
            {
                v.openText.clear();
                v.openPath.clear();
            }
            else if (v.unchecked && json(v.project) != v.candidate)
                v.previewDeferred = true;
            else if (v.unchecked == 1)
            {
                // The refused edit is taken back. Edits made on top of one stay, for Undo or a correction.
                v.project.Parse(v.checkedWidget.c_str());
                v.dirty = v.checkedDirty;
                v.unchecked = 0;
                v.keepFields = true;
                v.saveRequest = false;
                if (v.layer >= int(v.project["layers"].Size()))
                    v.layer = -1;
                if (v.argument >= int(v.project["arguments"].Size()))
                    v.argument = -1;
            }
        }
    }
    if (v.imageExport.valid() && v.imageExport.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            v.status = "Exported Apex images to " + v.imageExport.get();
        }
        catch (const std::exception &error)
        {
            v.status = std::string("Image export failed. ") + error.what();
        }
    }
    if (v.nativeDecompileLoad.valid() &&
        v.nativeDecompileLoad.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        try
        {
            const auto path = v.nativeDecompileLoad.get();
            if (!s.ruiDecompile)
            {
                J control;
                control.Parse(read(path_utf8(path)).c_str());
                if (control.HasParseError() || !is_native_rui_project(control))
                    throw Error("The RUI could not be read.");
                if (openNative(path, control, true))
                    v.status = "Opened. Use File, Save project to keep a copy.";
            }
        }
        catch (const std::exception &cause)
        {
            v.status = std::string("RUI decompile failed. ") + cause.what();
            v.inspector = v.status;
            v.selectTab = 1;
        }
    }
    const bool busy = s.running || !s.queue.empty() || v.awaiting != 0 || v.nativeDecompileLoad.valid();
    if (v.lastPage != s.page)
    {
        v.lastPage = s.page;
        v.selectTab = s.page == NativeRuiPage ? 2 : 0;
        v.dragLayer = -1;
    }
    if (ruiTabRequest >= 0)
        v.selectTab = std::exchange(ruiTabRequest, -1);
    ImGuiID propertiesPopup = 0;
    bool openNativeOperation = false, openDiscardDialog = false, openNativeImage = false;
    auto loadFields = [&](const char *mode, const V &object) {
        v.modal = mode;
        v.fields.clear();
        if (object.IsObject())
            for (auto it = object.MemberBegin(); it != object.MemberEnd(); ++it)
                v.fields[it->name.GetString()] = it->value.IsString() ? it->value.GetString() : json(it->value);
        for (auto key : {"x", "y", "width", "height", "rotation"})
            if (object.IsObject() && object.HasMember(key) && object[key].IsDouble())
            {
                char text[32];
                std::snprintf(text, sizeof text, "%g", std::round(object[key].GetDouble() * 100.0) / 100.0);
                v.fields[key] = text; // Two decimals keep drag results readable.
            }
        for (auto key : {"bindings", "animations"})
            if (object.IsObject() && object.HasMember(key) && object[key].IsObject())
            {
                // Present the backend's canonical objects in the dialog's line syntax.
                std::string lines;
                for (auto it = object[key].MemberBegin(); it != object[key].MemberEnd(); ++it)
                {
                    if (!lines.empty())
                        lines += "\n";
                    lines += it->name.GetString();
                    if (it->value.IsString())
                    {
                        lines += " = ";
                        lines += it->value.GetString();
                        continue;
                    }
                    lines += ":";
                    if (!it->value.IsArray())
                        continue;
                    bool first = true;
                    for (const auto &frame : it->value.GetArray())
                    {
                        if (!frame.IsObject() || !frame.HasMember("time") || !frame["time"].IsNumber() ||
                            !frame.HasMember("value") || !frame["value"].IsNumber())
                            continue;
                        char buffer[96];
                        std::snprintf(buffer, sizeof buffer, "%s %g=%g", first ? "" : ",", frame["time"].GetDouble(),
                                      frame["value"].GetDouble());
                        lines += buffer;
                        first = false;
                        if (frame.HasMember("ease") && frame["ease"].IsString() &&
                            std::string_view(frame["ease"].GetString()) != "linear")
                        {
                            lines += " ";
                            lines += frame["ease"].GetString();
                        }
                    }
                }
                v.fields[key] = lines;
            }
    };
    auto openModal = [&](const char *mode, const V &object) {
        loadFields(mode, object);
        ImGui::OpenPopup(propertiesPopup);
    };
    auto newProject = [&]() {
        v.project.Parse(kRuiUntitledProject);
        v.images.clear();
        v.path.clear();
        v.dirty = false;
        v.unchecked = 0;
        v.overrides.SetObject();
        v.layer = v.argument = -1;
        v.discardAction = 0;
        v.canvasWhole = true;
        v.canvasContentKey.clear();
        requestPreview();
    };
    auto openProject = [&](const std::string &path, bool discardConfirmed = false) {
        try
        {
            const auto file = path_utf8(path);
            J candidate;
            candidate.Parse(read(file).c_str());
            if (!candidate.HasParseError() && interact::is_document(candidate))
            {
                interact::open_document(s, file);
                return;
            }
            if (!candidate.HasParseError() && is_native_rui_project(candidate))
            {
                if (openNative(path_text(fs::absolute(file).lexically_normal(), false), candidate))
                    v.status = "Opened the RUI project";
                return;
            }
            if (candidate.HasParseError() || str(candidate, "format") != "s3-rui-preview")
                throw Error("Choose a widget, RUI project or prompts file.");
            if (v.dirty && !discardConfirmed)
            {
                v.pendingPath = path;
                v.discardAction = 2;
                openDiscardDialog = true;
                return;
            }
            // It replaces the open widget only when its check has passed.
            v.discardAction = 0;
            v.openPath = path;
            v.openFrom = json(v.project);
            if (candidate.HasMember("layers") && candidate["layers"].IsArray())
            {
                for (auto &layer : candidate["layers"].GetArray())
                {
                    auto source = str(layer, "image_path");
                    if (str(layer, "kind") == "image" && !source.empty() && path_utf8(source).is_relative())
                    {
                        const auto resolved = fs::absolute(file.parent_path() / path_utf8(source)).lexically_normal();
                        setText(layer, "image_path", path_text(resolved, false), candidate.GetAllocator());
                    }
                }
            }
            v.openText = json(candidate);
            requestPreview();
            v.selectTab = 0;
        }
        catch (const std::exception &error)
        {
            v.status = error.what();
        }
    };
    auto save = [&](bool asNew) {
        v.closeSaved = false;
        auto path = asNew || v.path.empty() ? pick(false, true) : v.path;
        if (path.empty())
            return;
        v.sentWidget = json(v.project);
        write(scratch, v.sentWidget);
        v.savePath = path;
        v.saving = true;
        v.nativeJob = false;
        v.awaiting = s.completed.load() + 1;
        enqueue(s, {"rui-project", "validate", "--input", path_text(scratch, false), "--output", path});
        v.status = "Validating and saving project...";
    };
    auto imagePath = [&](const std::string &path) {
        auto image = path_utf8(path);
        if (image.is_relative() && !v.path.empty())
            image = path_utf8(v.path).parent_path() / image;
        return fs::absolute(image).lexically_normal();
    };
    auto imageLayer = [&](const std::string &path) -> RuiImageLayer & {
        const auto file = imagePath(path);
        auto [it, added] = v.images.try_emplace(file);
        if (added)
            it->second = load_rui_image(device, file);
        return it->second;
    };
    // Small picture of one layer with some canvas around it. Its images stay loaded while it is shown.
    std::set<fs::path> thumbImages;
    auto drawThumb = [&](int index, ImVec2 a, ImVec2 b) {
        auto *draw = ImGui::GetWindowDrawList();
        const auto background = hex(str(v.preview, "background"));
        draw->AddRectFilled(a, b, background);
        if (!v.preview.HasMember("preview_layers") || index < 0 || index >= int(v.preview["preview_layers"].Size()))
            return;
        const auto &layer = v.preview["preview_layers"][index];
        const auto &bounds = layer["bounds"];
        const double left = bounds[0].GetDouble(), top = bounds[1].GetDouble(), w = bounds[2].GetDouble() - left,
                     h = bounds[3].GetDouble() - top;
        if (!(w > 0) || !(h > 0))
            return;
        const float scale = std::min((b.x - a.x) / float(w), (b.y - a.y) / float(h)) / 1.2f;
        const ImVec2 middle{(a.x + b.x) * .5f, (a.y + b.y) * .5f}, half{float(w) * scale * .5f, float(h) * scale * .5f};
        const ImVec2 low{middle.x - half.x, middle.y - half.y}, high{middle.x + half.x, middle.y + half.y};
        const auto color = hex(str(layer, "color"));
        const auto kind = str(layer, "kind");
        draw->PushClipRect(a, b, true);
        if (kind == "rectangle")
            draw->AddRectFilled(low, high, color);
        else if (kind == "ellipse")
            draw->AddEllipseFilled(middle, half, color);
        else if (kind == "image")
        {
            const auto file = imagePath(str(layer, "image_path"));
            thumbImages.insert(file);
            const auto &image = imageLayer(path_text(file, false));
            if (image.error.empty() && image.texture.GetSRV())
                draw->AddImage((ImTextureID)(intptr_t)image.texture.GetSRV(), low, high, {0, 0}, {1, 1}, color);
            else
                rsr::ui::draw_icon(draw, rsr::ui::Icon::Warning, middle, (b.y - a.y) * .5f, rsr::ui::tok().warn);
        }
        else
        {
            const auto words = layer.HasMember("rendered_text") ? str(layer, "rendered_text") : str(layer, "text");
            const float size = float(layer["font_size"].GetDouble()) * scale, wrap = std::max(1.f, high.x - low.x);
            const auto area = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, wrap, words.c_str());
            const auto align = str(layer, "align");
            const float x = align == "center" ? (wrap - area.x) * .5f : align == "right" ? wrap - area.x : 0.f;
            draw->AddText(ImGui::GetFont(), size, {low.x + x, low.y}, color, words.c_str(), nullptr, wrap);
        }
        draw->PopClipRect();
    };
    auto placeNewLayer = [&](J &item, bool keepAspect = false) {
        const double cw = v.project["width"].GetDouble(), ch = v.project["height"].GetDouble();
        double w = cw * .28, h = ch * .16;
        if (keepAspect)
        {
            const double ratio = item["width"].GetDouble() / item["height"].GetDouble();
            w = cw * .3;
            h = w / ratio;
            if (h > ch * .4)
            {
                h = ch * .4;
                w = h * ratio;
            }
        }
        item["width"].SetDouble(w);
        item["height"].SetDouble(h);
        if (str(item, "kind") == "text")
        {
            item["font_size"].SetInt(int(std::clamp(ch * .055, 24., 1024.)));
            const auto background = hex(str(v.project, "background"));
            const float light = ((background & 255) * .2126f + ((background >> 8) & 255) * .7152f +
                                 ((background >> 16) & 255) * .0722f) /
                                255.f;
            setText(item, "color", light > .5f ? "#202020" : "#FFFFFF", item.GetAllocator());
        }
        setText(item, "anchor", "center", item.GetAllocator());
        // Only a place picked on the canvas counts. The pointer of a menu or button is not one.
        const auto mouse = v.spawnAt.value_or(ImVec2{});
        const bool over = v.spawnAt && v.canvasScale > 0 && v.canvasPane.Contains(mouse) && mouse.x >= v.canvasOrigin.x && mouse.y >= v.canvasOrigin.y &&
                          mouse.x < v.canvasEnd.x && mouse.y < v.canvasEnd.y;
        item["x"].SetDouble(over ? (mouse.x - v.canvasOrigin.x) / v.canvasScale - cw * .5 : 0.);
        item["y"].SetDouble(over ? (mouse.y - v.canvasOrigin.y) / v.canvasScale - ch * .5 : 0.);
        v.spawnAt.reset();
    };
    auto openImageLayer = [&](const std::string &path) {
        try
        {
            const auto &image = imageLayer(path);
            if (!image.error.empty())
                throw Error(image.error);
            J item;
            item.Parse(R"({"name":"Image","kind":"image","anchor":"center","x":0,"y":0,"width":400,"height":400,)"
                       R"("color":"#FFFFFF","text":"","font_size":32,"align":"left","visible":true})");
            setText(item, "name", path_text(path_utf8(path).stem()), item.GetAllocator());
            setText(item, "image_path", path_text(imagePath(path), false), item.GetAllocator());
            const double scale = std::min({1.0, v.project["width"].GetDouble() * .6 / double(image.texture.width),
                                           v.project["height"].GetDouble() * .6 / double(image.texture.height)});
            item["width"].SetDouble(double(image.texture.width) * scale);
            item["height"].SetDouble(double(image.texture.height) * scale);
            placeNewLayer(item, true);
            J draft;
            draft.CopyFrom(v.project, draft.GetAllocator());
            V added;
            added.CopyFrom(item, draft.GetAllocator());
            draft["layers"].PushBack(added, draft.GetAllocator());
            v.layer = int(draft["layers"].Size()) - 1;
            v.argument = -1;
            editWidget(json(draft));
        }
        catch (const std::exception &error)
        {
            v.status = std::string("Image could not be opened. ") + error.what();
        }
    };
    const auto submitNative = [&](std::vector<std::string> args, bool writesOutput) {
        enqueue(s, std::move(args), writesOutput);
        v.nativeJob = true;
        // The running job has already left the queue but has not completed yet.
        v.awaiting = s.completed.load() + s.queue.size() + (s.running ? 1 : 0);
        v.status = "Working...";
    };
    const auto decompileNative = [&](std::vector<std::string> args) {
        if (args.size() <= 2 || args[2].empty() || args[2].starts_with("--"))
            throw Error("Choose a game package (.rpak).");
        const auto folder = rui_decompile_folder();
        args.emplace_back("--output");
        args.push_back(path_text(folder, false));
        // Each preview owns an isolated decompile directory.
        args.insert(args.end(), {"--stage-cache", "off"});
        v.selectTab = 2;
        v.status = "Opening the requested widget...";
        v.nativeDecompileLoad = std::async(std::launch::async, [args = std::move(args), folder, python = s.python] {
            std::string output;
            const auto code = process(args, python, &output, nullptr);
            const auto control = folder / "control.json";
            if (code != 0 || !fs::is_regular_file(control))
                throw Error(output.empty() ? "The RUI could not be opened, and no reason was given. Try it again." : output);
            return path_text(control, false);
        });
    };
    if (!busy && s.ruiDecompile)
    {
        auto [package, asset] = std::move(*s.ruiDecompile);
        s.ruiDecompile.reset();
        v.openFor = -1;
        v.inspectorAction = "decompile";
        try
        {
            decompileNative({"rui", "decompile", std::move(package), "--asset", std::move(asset)});
        }
        catch (const std::exception &cause)
        {
            v.status = cause.what();
            v.selectTab = 2;
        }
    }
    auto &droppedImage = s.values["rui/native/@dropped-image"];
    if (!busy && !droppedImage.empty())
        v.selectTab = 0;
    auto &droppedLayout = s.values["rui/native/@dropped-layout"];
    if (!busy && !droppedLayout.empty())
    {
        enqueue(s, {"rui", "inspect", droppedLayout}, false);
        droppedLayout.clear();
        s.error.clear();
        v.inspectorAction = "inspect";
        v.nativeJob = true;
        // The running job has already left the queue but has not completed yet.
        v.awaiting = s.completed.load() + s.queue.size() + (s.running ? 1 : 0);
        v.selectTab = 1;
        v.status = "Reading RSX RUI layout...";
    }
    auto &droppedProject = s.values["rui/native/@dropped-project"];
    if (!busy && (v.previewDeferred || !v.openText.empty()) && !v.saveRequest)
        requestPreview();
    if (!busy && !v.awaiting && !droppedProject.empty())
    {
        auto path = droppedProject;
        droppedProject.clear();
        openProject(path);
    }
    // Lists the widgets of 1 package; the result opens in "Game RUI list".
    const auto listPackage = [&](const std::string &path) {
        const auto &actions = s.catalog["tools"][NativeRuiPage]["actions"];
        for (unsigned i = 0; i < actions.Size(); ++i)
            if (str(actions[i], "id") == "list")
            {
                s.tool = NativeRuiPage;
                s.action = i;
                s.values["rui/list/path"] = path;
                v.nativeWidgets.SetArray();
                v.inspectorAction = "list";
                submitNative(arguments(s), false);
                return true;
            }
        return false;
    };
    auto &captureOpen = s.values["rui/native/@capture-open"];
    if (!busy && !v.awaiting && v.captureWidget)
    {
        // The Browse RPAK Widgets result is in; pick the widget exactly as its filter and list would.
        v.captureWidget = false;
        v.openWidgets = false;
        const auto &query = s.values["rui/native/@capture-select"];
        std::string guid;
        if (v.nativeWidgets.IsArray())
            for (const auto &widget : v.nativeWidgets.GetArray())
                if (query.empty() || lower(str(widget, "name") + "   " + str(widget, "guid")).find(query) !=
                                         std::string::npos)
                {
                    guid = str(widget, "guid");
                    break;
                }
        if (!guid.empty())
        {
            captureOpen.clear();
            std::vector<std::string> args{"rui", "decompile", s.values["rui/list/path"], "--asset", guid};
            v.inspectorAction = "decompile";
            try
            {
                decompileNative(std::move(args));
            }
            catch (const std::exception &cause)
            {
                v.status = cause.what();
            }
        }
        else if (captureOpen.empty() && !v.nativeWidgets.Empty())
            v.status = "No RUI widget matches the capture selection";
    }
    if (!busy && !v.awaiting && !v.captureWidget && !captureOpen.empty())
    {
        // Each listed path opens through the route a drop of that file takes; RPAKs browse their widgets.
        const auto split = captureOpen.find(';');
        auto path = captureOpen.substr(0, split);
        captureOpen = split == std::string::npos ? std::string() : captureOpen.substr(split + 1);
        path.erase(0, path.find_first_not_of(" \t\""));
        path.erase(path.find_last_not_of(" \t\"") + 1);
        const auto extension = lower(path_text(path_utf8(path).extension()));
        if (extension == ".rpak")
            v.captureWidget = listPackage(path);
        else if (extension == ".json")
            openProject(path);
        else if (extension == ".cpp" || extension == ".txt")
            droppedLayout = path;
        else if (is_rui_image_file(extension))
            droppedImage = path;
    }
    auto &preparedOperation = s.values["rui/native/@prepared-operation"];
    static std::string tutorialFields;      // "key=value" lines waiting for the properties panel
    static bool tutorialAdvanced = false;   // open the Animation header and its Advanced tree once
    bool tutorialLinksOpen = false, tutorialAdvancedOpen = false;
    std::optional<rui_look::Sheet> sheet; // the cells that show the selection while its properties are drawn
    auto propertiesEditor = [&](bool inlinePanel) {
        const auto closeSheet = [&] {
            if (sheet)
                sheet->finish();
            sheet.reset();
        };
        if (!inlinePanel)
            ImGui::TextUnformatted(v.modal.c_str());
        // Argument link beside a bindable layer property: writes or removes only that
        // property's "prop = argument" line in the layer's bindings.
        struct Link
        {
            std::vector<std::string> rows; // the lines of the other properties
            std::string bound, linked, label;
        };
        auto readLink = [&](const std::string &property) {
            Link result;
            auto &[rows, bound, linked, label] = result;
            {
                const std::string &lines = v.fields["bindings"];
                size_t start = 0;
                while (start <= lines.size())
                {
                    const size_t end = std::min(lines.find_first_of("\n;", start), lines.size());
                    auto row = rui_motion::trimmed(std::string_view(lines).substr(start, end - start));
                    start = end + 1;
                    if (row.empty())
                        continue;
                    const auto split = row.find('=');
                    if (split != std::string::npos && rui_motion::trimmed(row.substr(0, split)) == property)
                        bound = rui_motion::trimmed(row.substr(split + 1));
                    else
                        rows.push_back(std::move(row));
                }
            }
            for (const auto &entry : v.project["arguments"].GetArray())
                if (str(entry, "name") == bound)
                    linked = bound;
            result.label = linked.empty() ? std::string(bound.empty() ? "@" : "fx") : "@" + linked;
            return result;
        };
        auto linkButton = [&](const char *property, const Link &state, ImVec2 size) {
            const auto &bound = state.bound, &linked = state.linked;
            auto store = [&](const std::string &expression) {
                auto rows = state.rows;
                if (!expression.empty())
                    rows.push_back(std::string(property) + " = " + expression);
                std::string joined;
                for (const auto &row : rows)
                    joined += (joined.empty() ? "" : "\n") + row;
                v.fields["bindings"] = joined;
                v.applyNow = inlinePanel;
            };
            ImGui::PushID(property);
            ImGui::PushID("argument-link");
            const bool active = !bound.empty();
            if (active)
                ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
            else if (sheet)
                ImGui::PushStyleColor(ImGuiCol_Button, rui_look::rgb(0x1d1e20, 24));
            if (sheet)
            {
                ImGui::PushStyleColor(ImGuiCol_Text, active ? rui_look::kWhite : rui_look::kInkDim);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {2, 0});
            }
            const bool open = ImGui::Button(state.label.c_str(), size);
            if (sheet)
            {
                ImGui::PopStyleVar();
                ImGui::PopStyleColor(active ? 1 : 2);
            }
            if (open)
                ImGui::OpenPopup("links");
            RSR_TUT_CONTROL_N("reinterface.link.", property);
            if (active)
                ImGui::PopStyleColor();
            if (!linked.empty())
                tip(("Linked to argument '" + linked + "'. Its value drives this property. Click to change or unlink.")
                        .c_str());
            else if (!bound.empty())
                tip(("Driven by the expression: " + bound + "\nClick to link an argument instead or remove it.")
                        .c_str());
            else
                tip("Link this property to an argument so the argument's value drives it.");
            if (ImGui::BeginPopup("links"))
            {
                RSR_TUT_TARGET_WINDOW("reinterface.links_menu");
                tutorialLinksOpen = true;
                ImGui::TextDisabled("Link %s to argument", property);
                bool any = false;
                for (const auto &entry : v.project["arguments"].GetArray())
                {
                    const auto name = str(entry, "name"), kind = str(entry, "kind");
                    if (!rui_motion::argumentFits(property, kind))
                        continue;
                    any = true;
                    if (ImGui::Selectable((name + "  (" + kind + ")").c_str(), name == linked))
                        store(name);
                }
                if (!any)
                    ImGui::TextDisabled(rui_motion::colorProperty(property)  ? "No color arguments yet."
                                        : rui_motion::boolProperty(property) ? "No bool, int or float arguments yet."
                                                                             : "No int or float arguments yet.");
                if (!bound.empty())
                {
                    ImGui::Separator();
                    if (ImGui::Selectable(linked.empty() ? "Remove expression" : "Unlink"))
                        store({});
                    RSR_TUT_CONTROL("reinterface.unlink");
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
            ImGui::PopID();
        };
        auto fieldNotes = [&](const char *key) {
            RSR_TUT_TARGET_N("reinterface.field.", key);
            v.fieldTyped |= inlinePanel && ImGui::IsItemEdited();
            if (inlinePanel && ImGui::IsItemDeactivatedAfterEdit())
                v.applyNow = true;
            const std::pair<std::string_view, const char *> help[] = {
                {"name", "The name used to identify this layer, argument or canvas."},
                {"x", "Horizontal offset from the selected anchor, in logical canvas pixels."},
                {"y", "Vertical offset from the selected anchor, in logical canvas pixels."},
                {"width", "Width in logical canvas pixels, independent of preview zoom."},
                {"height", "Height in logical canvas pixels, independent of preview zoom."},
                {"color", "RGB color in #RRGGBB format. Images are tinted by this color."},
                {"background", "Canvas background in #RRGGBB format."},
                {"image_path", "Source image: PNG, JPEG, BMP, TGA, DDS or TIFF. PNG supports transparency."},
                {"text", "Displayed text. Insert named arguments to preview dynamic values."},
                {"font_size", "Text size in logical canvas pixels."},
                {"rotation", "Rotation in degrees, clockwise about the layer center."},
                {"opacity", "Opacity from 0 (transparent) to 1 (opaque). Fades multiply it."},
                {"fade_in", "Seconds to fade in from the start of the timeline. 0 disables."},
                {"fade_out", "Seconds to fade out before the end of the timeline. 0 disables."},
                {"duration", "Timeline length in seconds."}};
            for (const auto &[name, description] : help)
                if (name == key)
                {
                    tip(description);
                    break;
                }
        };
        // A cell with its control and, at its end, the property's link or another button.
        std::string cellLink;
        auto cell = [&](const char *label, bool wide, bool number, const auto &control, float extraWidth = 0.f,
                        const std::function<void()> &extra = {}) {
            const auto property = std::exchange(cellLink, {});
            const auto state = property.empty() ? Link{} : readLink(property);
            const float gap = 8 * rui_look::sc();
            const float linkWidth =
                property.empty() ? 0.f
                                 : std::clamp(ImGui::CalcTextSize(state.label.c_str()).x + gap, 28 * rui_look::sc(),
                                              std::max(28 * rui_look::sc(), sheet->most_tail()));
            const float tail = linkWidth > 0.f ? linkWidth + gap : extra ? extraWidth + gap : 0.f;
            sheet->begin(label, wide, number, state.linked.empty() ? state.bound : std::string(), tail);
            control(tail);
            sheet->release();
            if (linkWidth > 0.f)
            {
                sheet->tail(linkWidth);
                linkButton(property.c_str(), state, {linkWidth, 26 * rui_look::sc()});
            }
            else if (extra)
            {
                sheet->tail(extraWidth);
                extra();
            }
            sheet->end();
        };
        auto field = [&](const char *label, const char *key, bool wide = false, float extraWidth = 0.f,
                         const std::function<void()> &extra = {}) {
            const auto finish = [&] {
                fieldNotes(key);
            };
            if (sheet)
            {
                cell(label, wide, !wide,
                     [&](float) {
                         ImGui::InputText((std::string("##") + key).c_str(), &v.fields[key]);
                         sheet->release();
                         finish();
                     },
                     extraWidth, extra);
                return;
            }
            ImGui::SetNextItemWidth(inlinePanel ? -96.f : 360.f);
            ImGui::InputText(label, &v.fields[key]);
            finish();
            if (extra)
            {
                ImGui::SameLine();
                extra();
            }
        };
        // Colour field: swatch with picker beside the #RRGGBB text. Drags preview live; the edit applies on release.
        static bool colorPending = false;
        if (colorPending && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            colorPending = false;
            if (inlinePanel)
                v.applyNow = true;
        }
        auto colorField = [&](const char *label, const char *key) {
            auto &text = v.fields[key];
            float rgb[3] = {1.f, 1.f, 1.f};
            if (text.size() >= 7 && text[0] == '#')
            {
                for (int i = 0; i < 3; ++i)
                {
                    const auto channel = std::strtol(text.substr(1 + i * 2, 2).c_str(), nullptr, 16);
                    rgb[i] = float(channel) / 255.f;
                }
            }
            const auto swatch = [&] {
                ImGui::PushID(key);
                if (ImGui::ColorEdit3("##swatch", rgb,
                                      ImGuiColorEditFlags_NoInputs | ImGuiColorEditFlags_NoLabel |
                                          ImGuiColorEditFlags_PickerHueWheel))
                {
                    char buffer[8];
                    std::snprintf(buffer, sizeof buffer, "#%02X%02X%02X", int(std::lround(rgb[0] * 255.f)),
                                  int(std::lround(rgb[1] * 255.f)), int(std::lround(rgb[2] * 255.f)));
                    text = buffer;
                    // Live canvas feedback before the worker refresh.
                    auto live = [&](V &target) {
                        if (target.HasMember(key) && target[key].IsString())
                            target[key].SetString(buffer, v.preview.GetAllocator());
                    };
                    if (std::string_view(key) == "background")
                        live(v.preview);
                    else if (v.layer >= 0 && v.preview.HasMember("preview_layers") &&
                             v.layer < int(v.preview["preview_layers"].Size()))
                        live(v.preview["preview_layers"][v.layer]);
                    colorPending = true;
                }
                ImGui::PopID();
            };
            const auto notes = [&] {
                RSR_TUT_TARGET_N("reinterface.field.", key);
                v.fieldTyped |= inlinePanel && ImGui::IsItemEdited();
                if (inlinePanel && ImGui::IsItemDeactivatedAfterEdit())
                    v.applyNow = true;
                if (std::string_view(key) == "background")
                    tip("Canvas background. Click the swatch for a colour picker, or type #RRGGBB.");
                else
                    tip("RGB colour. Click the swatch for a colour picker, or type #RRGGBB. "
                        "Images are tinted by this colour.");
            };
            if (sheet)
            {
                cell(label, false, false, [&](float tail) {
                    sheet->release();
                    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,
                                        {4, std::max(0.f, (24 * rui_look::sc() - ImGui::GetFontSize()) * .5f)});
                    swatch();
                    ImGui::PopStyleVar();
                    ImGui::SameLine(0.f, 8 * rui_look::sc());
                    ImGui::SetNextItemWidth(sheet->rest(tail));
                    sheet->push(false);
                    ImGui::InputText((std::string("##") + key).c_str(), &text);
                    sheet->release();
                    notes();
                });
                return;
            }
            swatch();
            ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
            ImGui::SetNextItemWidth(inlinePanel ? -96.f : 330.f);
            ImGui::InputText(label, &text);
            notes();
        };
        auto choice = [&](const char *label, const char *key, std::initializer_list<const char *> options) {
            const auto menu = [&] {
                for (auto option : options)
                    if (ImGui::Selectable(option, v.fields[key] == option))
                    {
                        v.fields[key] = option;
                        v.applyNow = inlinePanel;
                    }
            };
            const auto notes = [&] {
                RSR_TUT_TARGET_N("reinterface.field.", key);
                if (std::string_view(key) == "anchor")
                    tip("Align this point of the layer to the same point of the canvas; X and Y offset it from there.");
                else if (std::string_view(key) == "align")
                    tip("Align text within the layer bounds: left, center or right.");
                else if (std::string_view(key) == "kind")
                    tip("Choose the kind of content this layer or argument contains.");
            };
            if (sheet)
            {
                cell(label, false, false, [&](float) {
                    if (ImGui::BeginCombo((std::string("##") + key).c_str(), v.fields[key].c_str()))
                    {
                        {
                            rui_look::MenuColors colors;
                            menu();
                        }
                        ImGui::EndCombo();
                    }
                    sheet->release();
                    notes();
                });
                return;
            }
            ImGui::SetNextItemWidth(inlinePanel ? -96.f : 360.f);
            if (ImGui::BeginCombo(label, v.fields[key].c_str()))
            {
                menu();
                ImGui::EndCombo();
            }
            notes();
        };
        auto link = [&](const char *property) {
            if (sheet)
            {
                cellLink = property; // the next cell shows it
                return;
            }
            const auto state = readLink(property);
            linkButton(property, state, {state.linked.empty() ? ImGui::GetFrameHeight() : 0.f, 0.f});
            ImGui::SameLine(0.f, ImGui::GetStyle().ItemInnerSpacing.x);
        };
        auto animationSection = [&]() {
            const bool active =
                !v.fields["bindings"].empty() || !v.fields["animations"].empty() ||
                (!v.fields["fade_in"].empty() && std::strtod(v.fields["fade_in"].c_str(), nullptr) > 0) ||
                (!v.fields["fade_out"].empty() && std::strtod(v.fields["fade_out"].c_str(), nullptr) > 0);
            if (!inlinePanel)
            {
                ImGui::SetNextItemOpen(active, ImGuiCond_Appearing);
                if (!ImGui::CollapsingHeader("Animation"))
                    return;
            }
            // Replace any existing line for the same property, then append the preset line.
            auto setLine = [&](const char *key, const std::string &property, const std::string &line) {
                std::istringstream lines(v.fields[key]);
                std::string kept;
                for (std::string row; std::getline(lines, row);)
                {
                    const auto name = rui_motion::trimmed(std::string_view(row).substr(0, row.find_first_of("=:")));
                    if (name.empty())
                        continue;
                    if (name != property)
                        kept += row + "\n";
                }
                v.fields[key] = kept + line;
            };
            auto number = [&](const char *key, double fallback) {
                char *end = nullptr;
                const double value = std::strtod(v.fields[key].c_str(), &end);
                return end && end != v.fields[key].c_str() ? value : fallback;
            };
            auto fmt = [](double value) {
                char text[32];
                std::snprintf(text, sizeof text, "%g", std::round(value * 100.0) / 100.0);
                return std::string(text);
            };
            const double duration = v.project.HasMember("duration") && v.project["duration"].IsNumber()
                                        ? v.project["duration"].GetDouble()
                                        : 2.0;
            std::string numericArgument;
            for (const auto &entry : v.project["arguments"].GetArray())
                if (str(entry, "kind") == "int" || str(entry, "kind") == "float")
                {
                    numericArgument = str(entry, "name");
                    break;
                }
            struct Preset
            {
                const char *name;
                const char *help;
            };
            static const Preset presets[] = {
                {"Fade in", "Fade from invisible over half a second."},
                {"Fade out", "Fade away before the timeline ends."},
                {"Spin", "One full turn per timeline loop."},
                {"Wobble", "Rock back and forth."},
                {"Pulse", "Opacity breathes in and out."},
                {"Blink", "Flash on and off twice per second."},
                {"Bob", "Float up and down."},
                {"Shake", "Quick side-to-side jitter."},
                {"Slide in from left", "Slide into place at the start."},
                {"Pop in", "Grow from small at the start."},
                {"Fill from argument", "Width follows the first number argument (0 to 100)."}};
            const auto addPreset = [&] {
                ImGui::SetNextItemWidth(inlinePanel ? -96.f : 360.f);
                if (ImGui::BeginCombo("Add preset", "Choose an animation"))
                {
                    for (const auto &preset : presets)
                    {
                        const std::string name = preset.name;
                        const bool disabled = name == "Fill from argument" && numericArgument.empty();
                        if (disabled)
                            ImGui::BeginDisabled();
                        if (ImGui::Selectable(preset.name))
                        {
                            v.applyNow = inlinePanel;
                            const double x = number("x", 0), y = number("y", 0), w = number("width", 100),
                                         h = number("height", 40);
                            if (name == "Fade in")
                                v.fields["fade_in"] = "0.5";
                            else if (name == "Fade out")
                                v.fields["fade_out"] = "0.5";
                            else if (name == "Spin")
                                setLine("animations", "rotation", "rotation: 0=0, " + fmt(duration) + "=360");
                            else if (name == "Wobble")
                                setLine("bindings", "rotation", "rotation = 8 * sin(time * tau * 2)");
                            else if (name == "Pulse")
                                setLine("bindings", "opacity", "opacity = 0.4 + 0.6 * pulse(time)");
                            else if (name == "Blink")
                                setLine("bindings", "visible", "visible = frac(time * 2) < 0.5");
                            else if (name == "Bob")
                                setLine("bindings", "y", "y = " + fmt(y) + " + 12 * sin(time * tau)");
                            else if (name == "Shake")
                                setLine("bindings", "x", "x = " + fmt(x) + " + 4 * sin(time * 60)");
                            else if (name == "Slide in from left")
                                setLine("animations", "x", "x: 0=" + fmt(x - w - 200) + ", 0.6=" + fmt(x) + " ease_out");
                            else if (name == "Pop in")
                            {
                                setLine("animations", "width",
                                        "width: 0=" + fmt(std::max(1.0, w * .2)) + ", 0.4=" + fmt(w) + " ease_out");
                                setLine("animations", "height",
                                        "height: 0=" + fmt(std::max(1.0, h * .2)) + ", 0.4=" + fmt(h) + " ease_out");
                            }
                            else if (name == "Fill from argument")
                                setLine("bindings", "width",
                                        "width = " + fmt(w) + " * clamp(" + numericArgument + " / 100, 0.01, 1)");
                        }
                        RSR_TUT_CONTROL_N("reinterface.preset.", preset.name);
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", disabled ? "Add a number argument first." : preset.help);
                        if (disabled)
                            ImGui::EndDisabled();
                    }
                    ImGui::EndCombo();
                }
                RSR_TUT_CONTROL("reinterface.add_preset");
                tip("Presets fill in the settings under Advanced. Press Play under the canvas to watch them.");
            };
            const auto clearAll = [&] {
                v.fields["bindings"].clear();
                v.fields["animations"].clear();
                v.fields["fade_in"] = v.fields["fade_out"] = "0";
                v.applyNow = inlinePanel;
            };
            const auto clearNotes = [&] {
                RSR_TUT_TARGET("reinterface.clear_animation");
                tip("Remove every animation from this layer.");
            };
            if (inlinePanel)
            {
                const auto place = rui_look::heading("Animation");
                const auto next = ImGui::GetCursorScreenPos();
                const float s = rui_look::sc(), w = rui_look::icon_text_width(rsr::ui::Icon::None, "Clear", false);
                if (active)
                {
                    if (rui_look::tool("Clear", rsr::ui::Icon::None, "Clear", {place.x + 36 * s - w, place.y},
                                       rui_look::kFlat, w, 32))
                        clearAll();
                    clearNotes();
                }
                ImGui::SetCursorScreenPos(next);
            }
            else
            {
                addPreset();
                ImGui::SameLine();
                if (rui_aligned_button("Clear"))
                    clearAll();
                clearNotes();
            }
            // Applied effects, one row each, removable without touching the text syntax.
            const auto trimmed = [](std::string_view text) { return rui_motion::trimmed(text); };
            bool anyEffect = false;
            for (auto [key, kind] : {std::pair{"bindings", "expression"}, std::pair{"animations", "keyframes"}})
            {
                std::vector<std::string> rows;
                std::istringstream lines(v.fields[key]);
                for (std::string row; std::getline(lines, row);)
                    if (!trimmed(row).empty())
                        rows.push_back(row);
                int removeRow = -1;
                for (int i = 0; i < int(rows.size()); ++i)
                {
                    ImGui::PushID(key);
                    ImGui::PushID(i);
                    const auto property = trimmed(rows[i].substr(0, rows[i].find_first_of("=:")));
                    if (inlinePanel)
                    {
                        if (rui_look::effect(property, kind,
                                             std::string_view(key) == "animations" ? rui_look::kGold : rui_look::kOrange,
                                             trimmed(rows[i])))
                            removeRow = i;
                    }
                    else
                    {
                        ImGui::BulletText("%s  (%s)", property.c_str(), kind);
                        tip(trimmed(rows[i]).c_str());
                        ImGui::SameLine();
                        if (ImGui::SmallButton("x"))
                            removeRow = i;
                    }
                    RSR_TUT_CONTROL_N("reinterface.effect_remove.", property);
                    tip("Remove this effect.");
                    ImGui::PopID();
                    ImGui::PopID();
                    anyEffect = true;
                }
                if (removeRow >= 0)
                {
                    rows.erase(rows.begin() + removeRow);
                    std::string joined;
                    for (const auto &row : rows)
                        joined += (joined.empty() ? "" : "\n") + row;
                    v.fields[key] = joined;
                    v.applyNow = inlinePanel;
                }
            }
            for (auto [key, label] : {std::pair{"fade_in", "Fade in"}, std::pair{"fade_out", "Fade out"}})
            {
                const double seconds = std::strtod(v.fields[key].c_str(), nullptr);
                if (seconds <= 0)
                    continue;
                ImGui::PushID(key);
                bool removed = false;
                if (inlinePanel)
                {
                    char length[64];
                    std::snprintf(length, sizeof length, "%g s", seconds);
                    removed = rui_look::effect(label, length, rui_look::kOrange, {});
                }
                else
                {
                    ImGui::BulletText("%s  %g s", label, seconds);
                    ImGui::SameLine();
                    removed = ImGui::SmallButton("x");
                }
                if (removed)
                {
                    v.fields[key] = "0";
                    v.applyNow = inlinePanel;
                }
                RSR_TUT_CONTROL_N("reinterface.fade_remove.", key);
                tip("Remove this fade.");
                ImGui::PopID();
                anyEffect = true;
            }
            if (!anyEffect)
                ImGui::TextDisabled("No animation yet. Add a preset.");
            if (inlinePanel)
                addPreset();
            if (std::exchange(tutorialAdvanced, false)) ImGui::SetNextItemOpen(true);
            if (ImGui::TreeNode("Advanced"))
            {
                RSR_TUT_CONTROL("reinterface.advanced");
                tutorialAdvancedOpen = true;
                field("Fade in (s)", "fade_in");
                field("Fade out (s)", "fade_out");
                ImGui::InputTextMultiline("Expressions", &v.fields["bindings"], {inlinePanel ? -1.f : 360.f, 70});
                RSR_TUT_TARGET("reinterface.expressions");
                v.fieldTyped |= inlinePanel && ImGui::IsItemEdited();
                if (inlinePanel && ImGui::IsItemDeactivatedAfterEdit())
                    v.applyNow = true;
                tip("One 'property = expression' per line, e.g. x = 40 * sin(time * tau) or visible = ammo > 0.\n"
                    "Properties: x y width height rotation opacity font_size visible color.\n"
                    "Use argument names, time, pi, tau, math operators and functions "
                    "such as sin cos clamp lerp pulse.\n"
                    "color takes a color argument name or #RRGGBB.");
                ImGui::InputTextMultiline("Keyframes", &v.fields["animations"], {inlinePanel ? -1.f : 360.f, 70});
                RSR_TUT_TARGET("reinterface.keyframes");
                v.fieldTyped |= inlinePanel && ImGui::IsItemEdited();
                if (inlinePanel && ImGui::IsItemDeactivatedAfterEdit())
                    v.applyNow = true;
                tip("One 'property: time=value [ease], ...' per line, e.g. rotation: 0=0, 1=180 ease_in_out.\n"
                    "Eases: linear step ease_in ease_out ease_in_out sine. Keyframes override expressions.");
                ImGui::TreePop();
            }
            else RSR_TUT_CONTROL("reinterface.advanced");
        };
        bool layer = v.modal == "Layer properties", argument = v.modal == "Argument properties",
             canvas = v.modal == "Canvas Settings";
        if (layer || argument || canvas)
            field("Name", "name", true);
        if (layer)
        {
            // Text and image layers keep their kind; shapes can switch between rectangle and ellipse.
            if (v.fields["kind"] == "rectangle" || v.fields["kind"] == "ellipse")
                choice("Shape", "kind", {"rectangle", "ellipse"});
            choice(
                "Anchor", "anchor",
                {"top_left", "top", "top_right", "left", "center", "right", "bottom_left", "bottom", "bottom_right"});
            link("x");
            field("X", "x");
            link("y");
            field("Y", "y");
            link("width");
            field("Width", "width");
            link("height");
            field("Height", "height");
            link("color");
            colorField("Color", "color");
            link("rotation");
            field("Rotation", "rotation");
            link("opacity");
            field("Opacity", "opacity");
            if (v.fields["kind"] == "image")
            {
                const float browseWidth = rui_look::icon_text_width(rsr::ui::Icon::None, "Browse...", false);
                field("Image path", "image_path", true, browseWidth, [&] {
                    if (sheet ? rui_look::tool("Browse...", rsr::ui::Icon::None, "Browse...", ImGui::GetCursorScreenPos(),
                                               rui_look::kDark, browseWidth, 26)
                              : rui_aligned_button("Browse..."))
                    {
                        auto path = pick();
                        if (!path.empty())
                        {
                            v.fields["image_path"] = std::move(path);
                            v.applyNow = inlinePanel;
                        }
                    }
                    RSR_TUT_TARGET("reinterface.browse_image");
                });
            }
            if (v.fields["kind"] == "text")
            {
                field("Text", "text", true);
                if (!v.project["arguments"].Empty())
                {
                    const auto menu = [&] {
                        for (const auto &entry : v.project["arguments"].GetArray())
                        {
                            const auto name = str(entry, "name");
                            if (ImGui::Selectable(name.c_str()))
                            {
                                auto &label = v.fields["text"];
                                if (label == "Text")
                                    label.clear();
                                label += "{" + name + "}";
                                v.applyNow = inlinePanel;
                            }
                            RSR_TUT_CONTROL_N("reinterface.insert.", name);
                        }
                    };
                    if (sheet)
                        cell("Insert argument", true, false, [&](float) {
                            if (ImGui::BeginCombo("##insert-argument", "Choose an argument"))
                            {
                                {
                                    rui_look::MenuColors colors;
                                    menu();
                                }
                                ImGui::EndCombo();
                            }
                            sheet->release();
                            RSR_TUT_CONTROL("reinterface.insert_argument");
                        });
                    else
                    {
                        ImGui::SetNextItemWidth(inlinePanel ? -96.f : 360.f);
                        if (ImGui::BeginCombo("Insert argument", "Choose an argument"))
                        {
                            menu();
                            ImGui::EndCombo();
                        }
                        RSR_TUT_CONTROL("reinterface.insert_argument");
                    }
                }
                link("font_size");
                field("Font size", "font_size");
                choice("Align", "align", {"left", "center", "right"});
            }
            link("visible");
            choice("Visible", "visible", {"true", "false"});
            closeSheet();
            if (v.edit >= 0 && v.edit < int(v.liveMotionErrors.size()) && !v.liveMotionErrors[v.edit].empty())
            {
                ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(245, 145, 45, 255));
                ImGui::TextWrapped("Expression error: %s", v.liveMotionErrors[v.edit].c_str());
                ImGui::PopStyleColor();
            }
            animationSection();
        }
        else if (argument)
        {
            choice("Type", "kind", {"string", "int", "float", "bool", "color"});
            if (v.fields["kind"] == "color")
                colorField("Default", "default");
            else
                field("Default", "default");
        }
        else if (canvas)
        {
            field("Width", "width");
            field("Height", "height");
            colorField("Background", "background");
            field("Duration (s)", "duration");
            choice("Loop", "loop", {"true", "false"});
        }
        else
            field("Value", "value");
        closeSheet();
        if (inlinePanel ? std::exchange(v.applyNow, false) : rui_aligned_button("Apply"))
        {
            v.fieldTyped = false;
            try
            {
                J draft;
                draft.CopyFrom(v.project, draft.GetAllocator());
                auto &allocator = draft.GetAllocator();
                auto setValue = [&](V &object, const char *key, const std::string &kind) {
                    auto value = v.fields[key];
                    if (kind == "string" || kind == "color")
                    {
                        setText(object, key, value, allocator);
                        return;
                    }
                    J parsed;
                    if (kind == "bool")
                    {
                        std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
                            return char(c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c);
                        });
                        if (value != "true" && value != "false")
                            throw Error("Choose true or false.");
                    }
                    parsed.Parse(value.c_str());
                    if (parsed.HasParseError() || (kind == "int" && !parsed.IsInt64()) ||
                        (kind == "float" && !parsed.IsNumber()) || (kind == "bool" && !parsed.IsBool()))
                        throw Error("\"" + value + "\" is not a " + (kind == "int" ? "whole number." : "number."));
                    V copy;
                    copy.CopyFrom(parsed, allocator);
                    if (object.HasMember(key))
                        object[key] = std::move(copy);
                    else
                        object.AddMember(V(key, allocator), copy, allocator);
                };
                if (layer || argument)
                {
                    auto &list = draft[argument ? "arguments" : "layers"];
                    V item(rapidjson::kObjectType);
                    for (auto key : argument
                                        ? std::vector<const char *>{"name", "kind"}
                                        : std::vector<const char *>{"name", "kind", "anchor", "color", "text", "align"})
                        setText(item, key, v.fields[key], allocator);
                    if (layer && v.fields["kind"] == "image")
                    {
                        if (v.fields["image_path"].empty())
                            throw Error("Choose an image file.");
                        const auto path = imagePath(v.fields["image_path"]);
                        const auto &image = imageLayer(path_text(path, false));
                        if (!image.error.empty())
                            throw Error(image.error);
                        setText(item, "image_path", path_text(path, false), allocator);
                    }
                    if (argument)
                        setValue(item, "default", v.fields["kind"]);
                    else
                    {
                        for (auto key : {"x", "y", "width", "height", "font_size", "visible"})
                            setValue(item, key,
                                     std::string(key) == "visible"     ? "bool"
                                     : std::string(key) == "font_size" ? "int"
                                                                       : "float");
                        for (auto key : {"rotation", "opacity", "fade_in", "fade_out"})
                            if (!v.fields[key].empty())
                                setValue(item, key, "float");
                        // The backend parses these text forms and returns canonical objects.
                        for (auto key : {"bindings", "animations"})
                            if (!v.fields[key].empty())
                                setText(item, key, v.fields[key], allocator);
                    }
                    if (layer && str(item, "kind") == "text" && str(item, "text").empty())
                        setText(item, "text", "SAMPLE TEXT", allocator);
                    if (v.edit < 0)
                    {
                        if (layer)
                            v.layer = int(list.Size());
                        else
                            v.argument = int(list.Size());
                        list.PushBack(item, allocator);
                    }
                    else
                    {
                        if (argument)
                        {
                            auto old = str(list[v.edit], "name");
                            if (v.overrides.HasMember(old.c_str()))
                                v.overrides.RemoveMember(old.c_str());
                        }
                        list[v.edit] = std::move(item);
                    }
                    editWidget(json(draft));
                }
                else if (canvas)
                {
                    setText(draft, "name", v.fields["name"], allocator);
                    setText(draft, "background", v.fields["background"], allocator);
                    setValue(draft, "width", "int");
                    setValue(draft, "height", "int");
                    if (!v.fields["duration"].empty())
                        setValue(draft, "duration", "float");
                    if (!v.fields["loop"].empty())
                        setValue(draft, "loop", "bool");
                    editWidget(json(draft));
                }
                else
                {
                    auto key = str(v.project["arguments"][v.edit], "name");
                    setText(v.overrides, key.c_str(), v.fields["value"], v.overrides.GetAllocator());
                    requestPreview();
                }
                if (!inlinePanel)
                    ImGui::CloseCurrentPopup();
            }
            catch (const std::exception &error)
            {
                v.status = error.what();
                v.saveRequest = false;
            }
        }
    };
    // Inline properties for the Widget mode selection: layer, argument, or the canvas when nothing is selected.
    auto propertiesPanel = [&]() {
        auto &layerList = v.project["layers"];
        auto &argumentList = v.project["arguments"];
        const char *mode = "Canvas Settings";
        const V *target = &v.project;
        int index = -1;
        if (v.layer >= 0 && v.layer < int(layerList.Size()))
        {
            mode = "Layer properties";
            target = &layerList[v.layer];
            index = v.layer;
        }
        else if (v.argument >= 0 && v.argument < int(argumentList.Size()))
        {
            mode = "Argument properties";
            target = &argumentList[v.argument];
            index = v.argument;
        }
        const std::string key = std::string(mode) + ":" + std::to_string(index) + ":" + json(*target);
        if (!v.applyNow && !ImGui::IsAnyItemActive())
            v.fieldTyped = false;
        if (std::exchange(v.keepFields, false) && v.edit == index && v.modal == mode)
            v.panelKey = key;
        if (key != v.panelKey && !v.applyNow && !ImGui::IsAnyItemActive())
        {
            loadFields(mode, *target);
            v.edit = index;
            v.panelKey = key;
            if (index >= 0 && std::string_view(mode) == "Argument properties")
            {
                const auto name = str(*target, "name");
                v.fields["value"] =
                    v.overrides.HasMember(name.c_str()) ? text(v.overrides, name.c_str()) : text(*target, "default");
            }
        }
        if (!tutorialFields.empty() && !busy && key == v.panelKey && rsr::ui::tutorial::in_workspace(path_utf8(v.path)))
        {
            std::istringstream lines(std::exchange(tutorialFields, {}));
            for (std::string line; std::getline(lines, line);)
                if (const auto split = line.find('='); split != std::string::npos)
                    v.fields[line.substr(0, split)] = line.substr(split + 1);
            v.applyNow = true;
        }
        const bool isLayer = std::string_view(mode) == "Layer properties";
        if (index < 0)
            sheet.emplace("Canvas", text(v.project, "width") + " x " + text(v.project, "height") + " pixels", nullptr);
        else
        {
            auto kind = str(*target, "kind");
            if (!kind.empty())
                kind[0] = char(std::toupper(static_cast<unsigned char>(kind[0])));
            sheet.emplace(str(*target, "name"),
                          isLayer ? kind + " on " + str(v.project, "name") : kind + " argument",
                          isLayer ? std::function<void(ImVec2, ImVec2)>([&](ImVec2 a, ImVec2 b) { drawThumb(index, a, b); })
                                  : nullptr);
            ImGui::BeginDisabled(busy);
            if (sheet->remove("delete"))
                v.deleteRequest = true;
            ImGui::EndDisabled();
            tip(!isLayer ? "Delete this argument." : v.selection.size() > 1 ? "Delete the selected layers." : "Delete this layer.");
        }
        propertiesEditor(true);
        if (index >= 0 && std::string_view(mode) == "Argument properties")
        {
            rui_look::heading("Preview");
            ImGui::SetNextItemWidth(-96.f);
            auto &value = v.fields["value"];
            const auto kind = str(*target, "kind");
            bool changed = false;
            if (kind == "bool")
            {
                bool on = lower(value) == "true" || value == "1";
                if (ImGui::Checkbox("Value", &on))
                {
                    value = on ? "true" : "false";
                    changed = true;
                }
                RSR_TUT_TARGET("reinterface.value");
            }
            else if (kind == "int")
            {
                int number = std::atoi(value.c_str());
                if (ImGui::DragInt("Value", &number, .1f))
                {
                    value = std::to_string(number);
                    changed = true;
                }
                RSR_TUT_TARGET("reinterface.value");
            }
            else if (kind == "float")
            {
                double number = std::strtod(value.c_str(), nullptr);
                if (ImGui::DragScalar("Value", ImGuiDataType_Double, &number, .01f, nullptr, nullptr, "%.4f") &&
                    std::isfinite(number))
                {
                    char digits[64];
                    std::snprintf(digits, sizeof digits, "%.9g", number);
                    value = digits;
                    changed = true;
                }
                RSR_TUT_TARGET("reinterface.value");
            }
            else
                changed = ImGui::InputText("Value", &value);
            if (kind != "bool" && kind != "int" && kind != "float") RSR_TUT_TARGET("reinterface.value");
            tip("Try a value on the canvas without changing the default.");
            if (changed)
            {
                // Bindings read the overrides every frame; text layers follow through the backend refresh.
                setText(v.overrides, str(*target, "name").c_str(), value, v.overrides.GetAllocator());
                requestPreview();
            }
        }
    };
    ImGui::PushID("original-rui-tool");
    // ReInterface text size: the ui_kit body size times the File menu scale; canvas content keeps its authored sizes.
    auto &textScaleSetting = s.values["rui/text-scale"];
    float textScale =
        textScaleSetting.empty() ? 1.18f : std::clamp(float(std::atof(textScaleSetting.c_str())), .8f, 2.f);
    ImGui::PushFont(nullptr, ::rsr::ui::met().type_body * textScale);
    const rui_look::TextScale paintedScale(textScale / 1.18f);
    // The user's own document returns when the tutorial ends. Applied when the worker is idle.
    static std::optional<std::tuple<std::string, std::string, int>> restoreWidget; // project json, path, mode
    if (!busy && restoreWidget)
    {
        const auto [before, path, mode] = std::move(*restoreWidget);
        restoreWidget.reset();
        v.project.Parse(before.c_str());
        v.path = path;
        v.mode = mode;
        v.dirty = false;
        v.unchecked = 0;
        v.overrides.SetObject();
        v.layer = v.argument = -1;
        v.images.clear();
        requestPreview();
    }
    // The game RUI the user had open returns when the tutorial ends. An empty path closes the practice file.
    static std::optional<std::pair<std::string, int>> restoreNative; // path, mode
    if (!busy && !v.nativePreviewLoad.valid() && restoreNative)
    {
        const auto [path, mode] = std::move(*restoreNative);
        restoreNative.reset();
        if (!path.empty())
        {
            openProject(path);
            v.selectTab = mode; // opening a game RUI switches the page
        }
        else if (!v.nativePath.empty() && rsr::ui::tutorial::in_workspace(path_utf8(v.nativePath)))
        {
            v.nativeProject.SetNull();
            v.nativePath.clear();
            v.nativeImages = {};
            v.nativePreview = {};
            v.nativeFieldsDirty = false;
        }
    }
    if (rsr::ui::tutorial::g_live)
    {
        namespace tut = rsr::ui::tutorial;
        const auto same = [](const std::string &path, const char *relative) {
            std::error_code error;
            return !path.empty() && fs::equivalent(path_utf8(path), tut::example(relative), error) && !error;
        };
        const bool practiceFile = !v.path.empty() && tut::in_workspace(path_utf8(v.path));
        const bool unsaved = v.dirty && !practiceFile;
        const auto named = [&](const char *list, std::string_view name) -> int {
            if (v.project.HasMember(list) && v.project[list].IsArray())
                for (unsigned i = 0; i < v.project[list].Size(); ++i)
                    if (str(v.project[list][i], "name") == name)
                        return int(i);
            return -1;
        };
        const auto layer = [&](std::string_view name) -> const V * {
            const int i = named("layers", name);
            return i < 0 ? nullptr : &v.project["layers"][i];
        };
        const auto argument = [&](std::string_view name) -> const V * {
            const int i = named("arguments", name);
            return i < 0 ? nullptr : &v.project["arguments"][i];
        };
        const auto number = [](const V *item, const char *key, double fallback) {
            return item && item->HasMember(key) && (*item)[key].IsNumber() ? (*item)[key].GetDouble() : fallback;
        };
        const auto has = [](const V *item, const char *group, const char *key) {
            return item && item->HasMember(group) && (*item)[group].IsObject() && (*item)[group].HasMember(key);
        };
        const auto anyLayer = [&](const auto &test) {
            return v.project.HasMember("layers") && v.project["layers"].IsArray() &&
                   std::any_of(v.project["layers"].Begin(), v.project["layers"].End(), test);
        };
        const V *chosen = v.layer >= 0 && v.project.HasMember("layers") && v.layer < int(v.project["layers"].Size())
                              ? &v.project["layers"][v.layer] : nullptr;
        const V *panel = layer("Panel"), *bar = layer("Bar"), *title = layer("Title"), *icon = layer("Icon"),
                *score = argument("score");
        const bool practice = v.mode == 0 && !busy && same(v.path, "reinterface/practice_widget.json");
        RSR_TUT_STATE("reinterface.idle", !busy);
        RSR_TUT_STATE("reinterface.unsaved", unsaved);
        RSR_TUT_STATE("reinterface.practice_open", practice);
        RSR_TUT_STATE("reinterface.blank_open", v.mode == 0 && !busy && same(v.path, "reinterface/blank_widget.json"));
        RSR_TUT_STATE("reinterface.bar_selected", chosen && chosen == bar);
        RSR_TUT_STATE("reinterface.health_selected", v.argument >= 0 && v.argument == named("arguments", "health"));
        RSR_TUT_STATE("reinterface.layer_selected", chosen != nullptr);
        RSR_TUT_STATE("reinterface.canvas_selected", v.layer < 0 && v.argument < 0);
        RSR_TUT_STATE("reinterface.multi_selected", v.selection.size() > 1);
        RSR_TUT_STATE("reinterface.bar_hidden", bar && bar->HasMember("visible") && !flag(*bar, "visible"));
        RSR_TUT_STATE("reinterface.whole_canvas_on", v.canvasWhole);
        RSR_TUT_STATE("reinterface.playing", v.playback.playing);
        RSR_TUT_STATE("reinterface.speed_changed", v.playback.speed != 1.);
        RSR_TUT_STATE("reinterface.widget_named", str(v.project, "name") != "Blank Widget");
        RSR_TUT_STATE("reinterface.background_set", str(v.project, "background") == "#18222C");
        RSR_TUT_STATE("reinterface.has_shape", anyLayer([](const V &item) { return str(item, "kind") == "rectangle" || str(item, "kind") == "ellipse"; }));
        RSR_TUT_STATE("reinterface.has_text", anyLayer([](const V &item) { return str(item, "kind") == "text"; }));
        RSR_TUT_STATE("reinterface.has_image", anyLayer([](const V &item) { return str(item, "kind") == "image"; }));
        RSR_TUT_STATE("reinterface.sized", number(chosen, "width", 0) == 600 && number(chosen, "height", 0) == 200);
        RSR_TUT_STATE("reinterface.centered", chosen && str(*chosen, "anchor") == "center" && number(chosen, "x", 1) == 0 && number(chosen, "y", 1) == 0);
        RSR_TUT_STATE("reinterface.see_through", number(chosen, "opacity", 1) < 1);
        RSR_TUT_STATE("reinterface.text_ready", anyLayer([](const V &item) { return str(item, "text") == "READY"; }));
        RSR_TUT_STATE("reinterface.can_redo", !v.redoStack.empty());
        RSR_TUT_STATE("reinterface.saved", practiceFile && v.status.starts_with("Saved "));
        RSR_TUT_STATE("reinterface.panel_moved", number(panel, "x", 0) != 0 || number(panel, "y", 0) != 0);
        RSR_TUT_STATE("reinterface.panel_resized", panel && (number(panel, "width", 600) != 600 || number(panel, "height", 220) != 220));
        RSR_TUT_STATE("reinterface.panel_rotated", number(panel, "rotation", 0) != 0);
        RSR_TUT_STATE("reinterface.tinted", anyLayer([](const V &item) { return str(item, "kind") == "image" && lower(str(item, "color")) != "#ffffff"; }));
        RSR_TUT_STATE("reinterface.images_exported", v.status.starts_with("Exported Apex images to"));
        RSR_TUT_STATE("reinterface.score_exists", practice && score);
        RSR_TUT_STATE("reinterface.score_int", score && str(*score, "kind") == "int");
        RSR_TUT_STATE("reinterface.score_default", number(score, "default", 0) == 50);
        RSR_TUT_STATE("reinterface.score_shown", anyLayer([](const V &item) { return str(item, "text").find("{score}") != std::string::npos; }));
        RSR_TUT_STATE("reinterface.score_previewed", v.overrides.HasMember("score"));
        RSR_TUT_STATE("reinterface.score_reset", score && !v.overrides.HasMember("score"));
        RSR_TUT_STATE("reinterface.bar_linked", has(bar, "bindings", "width"));
        const auto formula = [&](const V *item, const char *key, std::string_view word) {
            return has(item, "bindings", key) && json((*item)["bindings"][key]).find(word) != std::string::npos;
        };
        RSR_TUT_STATE("reinterface.bar_unlinked", bar && !has(bar, "bindings", "width"));
        RSR_TUT_STATE("reinterface.icon_hidden", icon && icon->HasMember("visible") && !flag(*icon, "visible"));
        RSR_TUT_STATE("reinterface.icon_turns", formula(icon, "rotation", "time"));
        RSR_TUT_STATE("reinterface.icon_conditional", formula(icon, "visible", "health"));
        RSR_TUT_STATE("reinterface.title_waves", formula(title, "y", "sin"));
        RSR_TUT_STATE("reinterface.icon_eased", has(icon, "animations", "rotation") &&
                          json((*icon)["animations"]["rotation"]).find("ease_in_out") != std::string::npos);
        RSR_TUT_STATE("reinterface.title_fades", number(title, "fade_in", 0) > 0);
        RSR_TUT_STATE("reinterface.title_keyed", has(title, "animations", "opacity"));
        RSR_TUT_STATE("reinterface.title_formula", has(title, "bindings", "opacity"));
        RSR_TUT_STATE("reinterface.icon_spins", has(icon, "animations", "rotation"));
        RSR_TUT_STATE("reinterface.icon_still", icon && number(icon, "fade_in", 0) <= 0 && number(icon, "fade_out", 0) <= 0 &&
                          (!icon->HasMember("bindings") || (*icon)["bindings"].ObjectEmpty()) &&
                          (!icon->HasMember("animations") || (*icon)["animations"].ObjectEmpty()));
        // The report text starts as a hint; a real report replaces it.
        RSR_TUT_STATE("reinterface.report_ready", !v.inspector.empty() && !v.inspector.starts_with("Open a RUI layout text export"));

        if (!busy)
        {
            if (const char *file = RSR_TUT_REQUEST("reinterface.load_example"))
            {
                if (unsaved)
                    v.status = "Save your widget first, then start the tutorial again.";
                else
                {
                    tut::on_exit([before = json(v.project), path = v.path, mode = v.mode] { restoreWidget.emplace(before, path, mode); });
                    v.mode = 0;
                    v.layer = v.argument = -1;
                    openProject(path_text(tut::example(file), false), true);
                }
            }
            // Every edit below works on the practice document only.
            if (practiceFile && v.mode == 0)
            {
                if (const char *file = RSR_TUT_REQUEST("reinterface.load_image"))
                    openImageLayer(path_text(tut::example(file), false));
                if (const char *fields = RSR_TUT_REQUEST("reinterface.set_fields"))
                    tutorialFields = fields;
                if (const char *pair = RSR_TUT_REQUEST("reinterface.preview_value"))
                {
                    const std::string line = pair;
                    const auto split = line.find('=');
                    const auto name = line.substr(0, split), value = split == std::string::npos ? std::string() : line.substr(split + 1);
                    if (value.empty())
                        v.overrides.RemoveMember(name.c_str());
                    else
                        setText(v.overrides, name.c_str(), value, v.overrides.GetAllocator());
                    v.panelKey.clear();
                    requestPreview();
                }
            }
            if (const char *file = RSR_TUT_REQUEST("reinterface.load_layout"))
                s.values["rui/native/@dropped-layout"] = path_text(tut::example(file), false);
        }
        const auto choose = [&](int layerIndex, int argumentIndex) {
            v.mode = 0;
            v.layer = layerIndex;
            v.argument = argumentIndex;
            v.selection.clear();
            if (layerIndex >= 0)
                v.selection = {layerIndex};
        };
        if (const char *name = RSR_TUT_REQUEST("reinterface.select_layer"))
            choose(named("layers", name), -1);
        if (const char *name = RSR_TUT_REQUEST("reinterface.add_to_selection"))
            if (const int i = named("layers", name); i >= 0)
            {
                v.selection.insert(i);
                v.layer = i;
                v.argument = -1;
            }
        if (const char *kind = RSR_TUT_REQUEST("reinterface.select_kind"))
            for (int i = int(v.project["layers"].Size()) - 1; i >= 0; --i)
                if (str(v.project["layers"][i], "kind") == kind)
                {
                    choose(i, -1);
                    break;
                }
        if (RSR_TUT_DO("reinterface.select_canvas"))
            choose(-1, -1);
        if (const char *name = RSR_TUT_REQUEST("reinterface.select_argument"))
            choose(-1, named("arguments", name));
        if (RSR_TUT_DO("reinterface.select_last_argument"))
            choose(-1, int(v.project["arguments"].Size()) - 1);
        if (const char *name = RSR_TUT_REQUEST("reinterface.open_advanced"))
        {
            choose(named("layers", name), -1);
            tutorialAdvanced = true;
        }
        // Shows the question about unsaved changes. Only on the practice widget, so no answer can lose real work.
        if (RSR_TUT_DO("reinterface.show_unsaved") && practice && !ImGui::IsPopupOpen("Unsaved project"))
        {
            v.discardAction = 1;
            openDiscardDialog = true;
        }
        if (RSR_TUT_DO("reinterface.play") && !v.playback.playing)
            v.playback.toggle(false);
        if (RSR_TUT_DO("reinterface.step_frame"))
            v.playback.step(1);
        if (RSR_TUT_DO("reinterface.half_speed"))
        {
            tut::on_exit([before = v.playback.speed] { v.playback.speed = before; });
            v.playback.speed = .5;
        }
        if (RSR_TUT_DO("reinterface.seek_middle"))
        {
            v.playback.playing = false;
            v.playback.seek(v.playback.length * .5);
        }
        if (RSR_TUT_DO("reinterface.show_report") && !ImGui::IsPopupOpen("Tool report"))
            v.openReport = true;
    }
    if (rsr::ui::tutorial::g_live)
    {
        namespace tut = rsr::ui::tutorial;
        const bool open = is_native_rui_project(v.nativeProject);
        const bool workspaceFile = open && !v.nativePath.empty() && tut::in_workspace(path_utf8(v.nativePath));
        const bool unsaved = nativeUnsaved();
        std::error_code error;
        const bool practice = workspaceFile && v.mode == 2 && !busy &&
                              fs::equivalent(path_utf8(v.nativePath), tut::example("nativerui/practice_control/control.json"), error);
        auto &images = v.nativeImages;
        const auto *picture = images.selected >= 0 && images.selected < int(images.layers.size()) ? &images.layers[images.selected] : nullptr;
        const V *curves = open ? native_rui_preview::field(v.nativeProject, "new_mapping_curves") : nullptr;
        const V *defaults = open ? native_rui_preview::field(v.nativeProject, "default_edits") : nullptr;
        const V *placement = open ? native_rui_preview::field(v.nativeProject, "script_placement") : nullptr;
        const std::string placed = placement && placement->IsObject() && placement->HasMember("mode") ? str(*placement, "mode") : "screen";
        const bool hasCurve = practice && curves && curves->IsArray() && !curves->Empty();
        auto *staged = v.stage.current();
        const bool live = v.mode == 2 && v.nativeView == 1;
        RSR_TUT_STATE("nativerui.idle", !busy);
        RSR_TUT_STATE("nativerui.unsaved", unsaved);
        RSR_TUT_STATE("nativerui.practice_open", practice);
        RSR_TUT_STATE("nativerui.game_widget_open", open && v.mode == 2 && !workspaceFile);
        RSR_TUT_STATE("nativerui.has_image", practice && !images.layers.empty());
        RSR_TUT_STATE("nativerui.image_moved", picture && (std::abs(picture->rect[0] + picture->rect[2] * .5f - .5f) > .01f ||
                                                              std::abs(picture->rect[1] + picture->rect[3] * .5f - .5f) > .01f));
        RSR_TUT_STATE("nativerui.image_faded", picture && picture->opacity < .79f);
        RSR_TUT_STATE("nativerui.image_1_key", picture && picture->keys.size() == 1);
        RSR_TUT_STATE("nativerui.image_2_keys", picture && picture->keys.size() >= 2);
        RSR_TUT_STATE("nativerui.image_new_pose", picture && picture->keys.size() == 1 && !images.preview && picture->rect != picture->keys[0].pose.rect);
        RSR_TUT_STATE("nativerui.image_playing", images.playing);
        RSR_TUT_STATE("nativerui.image_has_argument", images.arguments.find("show_bar") != std::string::npos);
        RSR_TUT_STATE("nativerui.image_bound", picture && !picture->bindings.empty());
        RSR_TUT_STATE("nativerui.default_changed", practice && defaults && defaults->IsObject() && !defaults->ObjectEmpty());
        RSR_TUT_STATE("nativerui.has_curve", hasCurve);
        RSR_TUT_STATE("nativerui.curve_has_key", hasCurve && std::any_of(curves->Begin(), curves->End(), [](const V &curve) {
                          const auto *keys = native_rui_preview::field(curve, "keys");
                          return keys && keys->IsArray() && keys->Size() > 2; }));
        RSR_TUT_STATE("nativerui.transform_editing", open && v.nativeProject.HasMember("transform_program"));
        RSR_TUT_STATE("nativerui.placed_plane", placed == "plane");
        RSR_TUT_STATE("nativerui.placed_sphere", placed == "sphere");
        RSR_TUT_STATE("nativerui.placed_embedded", placed == "embedded");
        RSR_TUT_STATE("nativerui.placed_screen", placed == "screen");
        RSR_TUT_STATE("nativerui.project_saved", v.status.starts_with("Saved decompiled RUI to"));
        RSR_TUT_STATE("nativerui.widget_on_stage", v.mode == 2 && ((staged && live) || (open && !workspaceFile)));
        RSR_TUT_STATE("nativerui.live_open", live);
        RSR_TUT_STATE("nativerui.live_turned", live && v.stage.view != 0);
        RSR_TUT_STATE("nativerui.live_playing", live && v.stage.play.playing);
        RSR_TUT_STATE("nativerui.live_from_playhead", live && v.stage.fromPlayhead);
        RSR_TUT_STATE("nativerui.live_has_state", live && staged && !staged->states.empty());
        RSR_TUT_STATE("nativerui.live_comparing", live && v.stage.compare && v.stage.reference.texture.GetSRV());
        RSR_TUT_STATE("nativerui.live_background", live && v.stage.background != 0);

        const V *program = open ? native_rui_preview::field(v.nativeProject, "transform_program") : nullptr;
        const auto filled = [&](const char *key) {
            const V *value = open ? native_rui_preview::field(v.nativeProject, key) : nullptr;
            return practice && value && value->IsObject() && !value->ObjectEmpty();
        };
        const V *layout = open ? native_rui_preview::field(v.nativeProject, "layout") : nullptr;
        const V *styles = layout ? native_rui_preview::field(*layout, "style_words") : nullptr;
        const auto hermite = [](const V &curve) { return str(curve, "interpolation") == "Hermite"; };
        RSR_TUT_STATE("nativerui.style_changed", practice && styles && styles->IsArray() && !styles->Empty() && (*styles)[0].IsArray() &&
                          (*styles)[0].Size() > 1 && (*styles)[0][1].IsUint() && (*styles)[0][1].GetUint() == 8);
        RSR_TUT_STATE("nativerui.slot_changed", filled("render_target_edits"));
        RSR_TUT_STATE("nativerui.input_bound", filled("image_defaults"));
        RSR_TUT_STATE("nativerui.binding_filled", ruiBindingOpen && !v.nativeImagePath.empty());
        RSR_TUT_STATE("nativerui.stock_curve_changed", filled("mapping_edits"));
        RSR_TUT_STATE("nativerui.has_hermite", hasCurve && std::any_of(curves->Begin(), curves->End(), hermite));
        RSR_TUT_STATE("nativerui.tangent_changed", hasCurve && std::any_of(curves->Begin(), curves->End(), [&](const V &curve) {
                          return hermite(curve) && std::any_of(curve["keys"].Begin(), curve["keys"].End(), [](const V &key) {
                                     return key["tangents"][0].GetDouble() != 0; }); }));
        RSR_TUT_STATE("nativerui.curve_3_channels", hasCurve && std::any_of(curves->Begin(), curves->End(), [](const V &curve) {
                          return curve.HasMember("channels") && curve["channels"].IsInt() && curve["channels"].GetInt() == 3; }));
        RSR_TUT_STATE("nativerui.transform_stock", practice && !program);
        RSR_TUT_STATE("nativerui.transform_has_group", practice && program && program->IsArray() && program->Size() > 1);
        RSR_TUT_STATE("nativerui.transform_2_rows", practice && program && program->IsArray() &&
                          std::any_of(program->Begin(), program->End(), [](const V &group) {
                              return group.HasMember("operands") && group["operands"].IsArray() && group["operands"].Size() > 1; }));
        RSR_TUT_STATE("nativerui.placed_nested", placed == "nested");
        RSR_TUT_STATE("nativerui.placed_prop", placed == "static_prop");
        RSR_TUT_STATE("nativerui.placed_depth", placement && placement->IsObject() && placement->HasMember("preview_depth") &&
                          (*placement)["preview_depth"].IsBool() && (*placement)["preview_depth"].GetBool());
        RSR_TUT_STATE("nativerui.live_wipe", live && v.stage.compareMode == 1);
        RSR_TUT_STATE("nativerui.live_blink", live && v.stage.compareMode == 2);
        RSR_TUT_STATE("nativerui.live_difference", live && v.stage.compareMode == 3);
        RSR_TUT_STATE("nativerui.live_mp4", live && v.stage.captureFormat == 0);
        RSR_TUT_STATE("nativerui.live_png", live && v.stage.captureFormat == 1);
        RSR_TUT_STATE("nativerui.live_ranged", live && v.stage.captureRange);

        const auto showEdit = [&](const char *part) {
            tut::on_exit([mode = v.mode, view = v.nativeView, shown = ruiShownSection] {
                v.mode = mode;
                v.nativeView = view;
                ruiTutorialSection = shown;
            });
            v.mode = 2;
            v.nativeView = 0;
            ruiTutorialSection = part;
        };
        if (!busy)
            if (const char *file = RSR_TUT_REQUEST("nativerui.load_example"))
            {
                if (unsaved)
                    v.status = "Save your project first, then start the tutorial again.";
                else
                {
                    tut::on_exit([path = open ? v.nativePath : std::string(), mode = v.mode] { restoreNative.emplace(path, mode); v.mode = mode; });
                    v.nativeView = 0;
                    openProject(path_text(tut::example(file), false));
                }
            }
        if (const char *part = RSR_TUT_REQUEST("nativerui.section"))
            showEdit(part);
        if (RSR_TUT_REQUEST("nativerui.show_every_part"))
        {
            tut::on_exit([all = ruiShowEveryPart] { ruiShowEveryPart = all; });
            ruiShowEveryPart = true;
        }
        if (const char *row = RSR_TUT_REQUEST("nativerui.open_row"))
        {
            // 1 row on each line; the first one names the part of the list it is in.
            const std::string_view text = row;
            showEdit(text.starts_with("job ")     ? "Render jobs"
                     : text.starts_with("Style ") ? "Styles"
                     : text.starts_with("group ") ? "Transforms"
                     : text.starts_with("new ") || text.starts_with("stock ") ? "Mappings" : "Arguments");
            ruiTutorialRows.clear();
            std::istringstream rows(row);
            for (std::string name; std::getline(rows, name);)
                ruiTutorialRows.push_back(name);
        }
        // Edits work on the practice project only.
        if (practice)
        {
            auto &alloc = v.nativeProject.GetAllocator();
            if (const char *file = RSR_TUT_REQUEST("nativerui.add_image"))
            {
                const auto width = v.nativePreview.width, height = v.nativePreview.height;
                images.add(path_text(tut::example(file), false), device, width > 0.f && height > 0.f ? width / height : 16.f / 9.f);
                images.selectTab = true;
            }
            if (const char *fields = images.selected >= 0 ? RSR_TUT_REQUEST("nativerui.set_image") : nullptr)
            {
                auto &target = images.layers[images.selected];
                std::istringstream lines(fields);
                for (std::string line; std::getline(lines, line);)
                {
                    const auto split = line.find('=');
                    if (split == std::string::npos)
                        continue;
                    const auto key = line.substr(0, split), value = line.substr(split + 1);
                    const float number = std::strtof(value.c_str(), nullptr);
                    if (key == "arguments")
                        images.arguments = value;
                    else if (key == "bindings")
                        target.bindings = value;
                    else
                    {
                        images.preview = images.playing = false;
                        (key == "x" ? target.rect[0] : key == "y" ? target.rect[1] : key == "opacity" ? target.opacity : images.time) = number;
                    }
                }
                images.dirty = true;
            }
            if (RSR_TUT_DO("nativerui.style_example"))
            {
                v.nativeProject["layout"]["style_words"][0][1].SetUint(8);
                v.nativeFieldsDirty = true;
            }
            if (RSR_TUT_DO("nativerui.slot_example"))
            {
                J scratch;
                const auto words = rui_decode_job_words(v.nativeProject["layout"]["job_records"][2], scratch.GetAllocator());
                if (words.Size() > 3)
                {
                    rui_member(rui_object(v.nativeProject, "render_target_edits", alloc), std::to_string(words[3].GetUint()).c_str(), alloc).SetUint(3);
                    v.nativeFieldsDirty = true;
                }
            }
            if (RSR_TUT_DO("nativerui.transform_example"))
            {
                // Reset, then Resize with 1 set of operands: the same groups Add rule would make.
                J program;
                program.Parse(R"([{"opcode":0,"operands":[]},{"opcode":4,"operands":[[0,0,0,0,0]]}])");
                rui_member(v.nativeProject, "transform_program", alloc).CopyFrom(program, alloc);
                v.nativeFieldsDirty = true;
            }
            if (RSR_TUT_DO("nativerui.curve_example"))
            {
                const auto &stockCurve = v.nativeProject["mapping_records"][0];
                V keys(stockCurve["keys"], alloc);
                keys[0]["values"][0].SetDouble(.5);
                rui_member(rui_object(v.nativeProject, "mapping_edits", alloc),
                           std::to_string(stockCurve["offset"].GetUint()).c_str(), alloc) = keys;
                v.nativeFieldsDirty = true;
            }
            if (hasCurve)
            {
                auto &added = v.nativeProject["new_mapping_curves"];
                if (RSR_TUT_DO("nativerui.key_example") && added[0]["keys"].Size() < 3)
                {
                    auto &keys = added[0]["keys"];
                    V key(keys[keys.Size() - 1], alloc);
                    key["time"].SetDouble(key["time"].GetDouble() + 1);
                    keys.PushBack(key, alloc);
                    v.nativeFieldsDirty = true;
                }
                if (RSR_TUT_DO("nativerui.channels_example"))
                {
                    added[0]["channels"].SetInt(3);
                    for (auto &key : added[0]["keys"].GetArray())
                        for (const char *field : {"values", "tangents"})
                            if (key.HasMember(field))
                            {
                                while (key[field].Size() > 3)
                                    key[field].PopBack();
                                while (key[field].Size() < 3)
                                    key[field].PushBack(0.f, alloc);
                            }
                    v.nativeFieldsDirty = true;
                }
                if (RSR_TUT_DO("nativerui.tangent_example"))
                    for (auto &curve : added.GetArray())
                        if (hermite(curve))
                        {
                            curve["keys"][0]["tangents"][0].SetDouble(2);
                            v.nativeFieldsDirty = true;
                            break;
                        }
            }
            if (const char *pair = RSR_TUT_REQUEST("nativerui.set_place"))
            {
                const std::string line = pair;
                const auto split = line.find('=');
                J value;
                value.Parse(line.substr(split == std::string::npos ? line.size() : split + 1).c_str());
                if (!value.HasParseError())
                {
                    rui_member(rui_object(v.nativeProject, "script_placement", alloc), line.substr(0, split).c_str(), alloc).CopyFrom(value, alloc);
                    v.nativeFieldsDirty = true;
                }
            }
            if (const char *mode = RSR_TUT_REQUEST("nativerui.set_placement"))
            {
                rui_member(rui_object(v.nativeProject, "script_placement", alloc), "mode", alloc).SetString(mode, alloc);
                v.nativeFieldsDirty = true;
            }
            if (const char *pair = RSR_TUT_REQUEST("nativerui.set_default"))
            {
                const std::string line = pair;
                const auto split = line.find('=');
                J value;
                value.Parse(line.substr(split == std::string::npos ? line.size() : split + 1).c_str());
                if (!value.HasParseError())
                    for (const auto &row : v.nativeProject["argument_descriptors"].GetArray())
                        if (str(row, "name") == line.substr(0, split))
                        {
                            rui_member(rui_object(v.nativeProject, "default_edits", alloc),
                                       std::to_string(row["offset"].GetUint()).c_str(), alloc).CopyFrom(value, alloc);
                            v.nativeFieldsDirty = true;
                        }
            }
        }
        if (const char *action = !busy && !ImGui::IsPopupOpen("###rui-operation") ? RSR_TUT_REQUEST("nativerui.operation") : nullptr)
        {
            const std::string_view name = action;
            // Only opens the window. Files that would be written point at the tutorial workspace; Run stays the user's click.
            if (name == "bundle" || name == "placement")
            {
                const std::string group = name == "bundle" ? "rui/bundle/" : "rui/export-script/";
                std::vector<std::pair<std::string, std::string>> before;
                for (const char *key : {"path", "output", "image", "anchor_job"})
                    if (const auto found = s.values.find(group + key); found != s.values.end())
                        before.emplace_back(found->first, found->second);
                    else if (std::string_view(key) == "path" || std::string_view(key) == "output")
                        before.emplace_back(group + key, std::string());
                tut::on_exit([before, &values = s.values] { for (const auto &[key, value] : before) values[key] = value; });
                s.values[group + "output"] = path_text(tut::workspace() / "nativerui" / "out", false);
            }
            if (name != "add-input" || !ruiBindingOpen)
            {
                v.mode = 2;
                v.nativeView = 0; // the menus' requests are served in the Edit view
                v.nativeRequest = name == "list" ? "browse" : std::string(name);
            }
        }
        if (const char *tab = RSR_TUT_REQUEST("nativerui.live_tab"))
        {
            tut::on_exit([mode = v.mode, view = v.nativeView] { v.mode = mode; v.nativeView = view; });
            v.mode = 2;
            v.nativeView = 1;
            v.stage.tutorialTab = tab;
        }
        if (RSR_TUT_DO("nativerui.live_play") && !v.stage.play.playing)
        {
            tut::on_exit([] { v.stage.play.playing = false; });
            v.stage.play.toggle(false);
        }
        if (const char *file = RSR_TUT_REQUEST("nativerui.live_reference"))
        {
            tut::on_exit([before = v.stage.referencePath, device] {
                v.stage.referencePath = before;
                v.stage.reference = before.empty() ? RuiImageLayer{} : load_rui_image(device, path_utf8(before));
            });
            v.stage.referencePath = path_text(tut::example(file), false);
            v.stage.reference = load_rui_image(device, path_utf8(v.stage.referencePath));
        }
    }
    else
    {
        // Nothing a tutorial asked for outlives it.
        tutorialFields.clear();
        tutorialAdvanced = false;
        ruiTutorialRows.clear();
    }
    propertiesPopup = ImGui::GetID("RUI properties");
    if (v.selectTab == 1)
    {
        v.openReport = true;
        v.selectTab = -1;
    }
    else if (v.selectTab >= 0)
    {
        v.mode = v.selectTab;
        v.selectTab = -1;
    }
    if (v.mode == 1)
        v.mode = 2;
    if (!busy && v.saveRequest)
    {
        // What is being typed becomes an edit first.
        if (v.fieldTyped && ImGui::IsAnyItemActive())
            ImGui::ClearActiveID();
        else if (!std::exchange(v.fieldTyped, false))
        {
            v.saveRequest = false;
            save(false);
        }
    }
    const auto newWidget = [&] {
        v.mode = 0;
        v.begun = true;
        if (v.dirty)
        {
            v.discardAction = 1;
            openDiscardDialog = true;
        }
        else
            newProject();
    };
    // Nothing is open, and nothing dropped on the page waits to be placed.
    const bool start = !v.begun && !rsr::ui::tutorial::g_live && v.path.empty() && v.nativePath.empty() && !v.dirty &&
                       v.stage.items.empty() && !v.nativeBundle.IsObject() && droppedImage.empty() &&
                       !(v.project.HasMember("layers") && v.project["layers"].IsArray() && !v.project["layers"].Empty());
    {
        // Shared shell: File menu, mode switch, Test in game and Build.
        const float s1 = rui_look::sc(), barHeight = 48 * s1, lineWidth = ImGui::GetContentRegionAvail().x;
        const ImVec2 bar = ImGui::GetCursorScreenPos();
        rui_look::fill(bar, {bar.x + lineWidth, bar.y + barHeight}, rui_look::rgb(0x26292f));
        const auto inBar = [&](float x, float height) { // where something of this height goes, in the middle of the bar
            return ImVec2{x, bar.y + (barHeight - height) * .5f};
        };
        const auto after = [&](float gap) { return ImGui::GetItemRectMax().x + gap * s1; };
        ImGui::SetCursorScreenPos(inBar(bar.x + 12 * s1, rsr::ui::met().control_h));
        auto next = rsr::ui::Module::ReInterface;
        rsr::ui::compact_module_dropdown(rsr::ui::Module::ReInterface, &next);
        RSR_TUT_TARGET("reinterface.module");
        if (next != rsr::ui::Module::ReInterface)
            switch_module(s, next);
        ImGui::BeginDisabled(busy);
        if (rui_look::tool("File", rsr::ui::Icon::None, "File", inBar(after(8), 36 * s1), rui_look::kFlat))
            ImGui::OpenPopup("rui-file-menu");
        RSR_TUT_CONTROL("reinterface.file");
        const float fileRight = after(0);
        if (RSR_TUT_DO("reinterface.open_file_menu")) ImGui::OpenPopup("rui-file-menu");
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("rui-file-menu"))
        {
            v.openFor = -1;
            if (ImGui::MenuItem("New widget"))
                newWidget();
            if (ImGui::MenuItem("Use prompts"))
                switch_module(s, rsr::ui::Module::ReConnect);
            RSR_TUT_TARGET("reinterface.file.prompts");
            if (ImGui::MenuItem("Open..."))
            {
                auto path = pick();
                if (!path.empty())
                    openProject(path);
            }
            ImGui::Separator();
            ImGui::SetNextItemWidth(160.f);
            int percent = int(std::lround(textScale * 100.f));
            if (ImGui::SliderInt("Text size", &percent, 80, 200, "%d%%"))
                textScaleSetting = std::to_string(percent / 100.f);
            ImGui::Separator();
            if (start || v.mode == 2)
            {
                if (ImGui::MenuItem("Save project...", nullptr, false, is_native_rui_project(v.nativeProject)))
                    v.nativeRequest = "save";
                RSR_TUT_TARGET("nativerui.file.save_project");
                ImGui::Separator();
                if (ImGui::MenuItem("Open a game RUI..."))
                {
                    v.nativeRequest = "browse";
                }
                RSR_TUT_TARGET("nativerui.file.browse");
            }
            else
            {
                if (ImGui::MenuItem("Undo", rsr::keys::label("rui.undo").c_str(), false,
                                    v.mode == 0 && !v.undoStack.empty()))
                    v.historyRequest = -1;
                RSR_TUT_CONTROL("reinterface.file.undo");
                if (ImGui::MenuItem("Redo", rsr::keys::label("rui.redo").c_str(), false,
                                    v.mode == 0 && !v.redoStack.empty()))
                    v.historyRequest = 1;
                ImGui::Separator();
                if (ImGui::MenuItem("Save", nullptr, false, v.mode == 0))
                    save(false);
                RSR_TUT_TARGET("reinterface.file.save");
                if (ImGui::MenuItem("Save as...", nullptr, false, v.mode == 0))
                    save(true);
                RSR_TUT_TARGET("reinterface.file.save_as");
            }
            ImGui::EndPopup();
        }
        ImGui::BeginDisabled(busy);
        if (rui_look::tool("Tools", rsr::ui::Icon::None, "Tools", inBar(fileRight, 36 * s1), rui_look::kFlat))
            ImGui::OpenPopup("rui-tools-menu");
        RSR_TUT_CONTROL("reinterface.tools");
        const float toolsRight = after(12);
        if (RSR_TUT_DO("reinterface.open_tools_menu")) ImGui::OpenPopup("rui-tools-menu");
        if (v.openTools)
            ImGui::OpenPopup("rui-tools-menu");
        v.openTools = false;
        RSR_TUT_STATE("reinterface.tools_menu_open", ImGui::IsPopupOpen("rui-tools-menu"));
        ImGui::EndDisabled();
        if (ImGui::BeginPopup("rui-tools-menu"))
        {
            RSR_TUT_TARGET_WINDOW("reinterface.tools_menu");
            struct Action
            {
                const char *label;
                const char *command;
            };
            const Action actions[] = {{"Read a layout text file...", "inspect"},
                                      {"Check layer data...", "jobs"},
                                      {"Build a RUI project...", "recompile"},
                                      {"Take out every RUI of a package...", "decompile-batch"},
                                      {"Build every project in a folder...", "recompile-batch"},
                                      {"Check every RUI of a package...", "validate-batch"}};
            const char *groups[] = {"Check", "Build", "Many at once"};
            for (int i = 0; i < int(std::size(actions)); ++i)
            {
                const int group = i < 2 ? 0 : i < 3 ? 1 : 2;
                if (i == 0 || i == 2 || i == 3)
                {
                    if (i)
                        ImGui::Separator();
                    ImGui::TextDisabled("%s", groups[group]);
                }
                if (ImGui::MenuItem(actions[i].label))
                {
                    v.inspectorAction = actions[i].command;
                    v.modal = actions[i].label;
                    v.modal.resize(v.modal.size() - std::strlen("..."));
                    for (unsigned toolGroup = 0; toolGroup < s.catalog["tools"].Size(); ++toolGroup)
                        if (str(s.catalog["tools"][toolGroup], "id") == "rui")
                        {
                            s.tool = toolGroup;
                            for (unsigned action = 0; action < s.catalog["tools"][toolGroup]["actions"].Size();
                                 ++action)
                                if (str(s.catalog["tools"][toolGroup]["actions"][action], "id") == v.inspectorAction)
                                    s.action = action;
                        }
                    openNativeOperation = true;
                }
                RSR_TUT_TARGET_N("reinterface.tools.", actions[i].command);
            }
            ImGui::Separator();
            if (ImGui::MenuItem("Last report...", nullptr, false, !v.inspector.empty()))
                v.openReport = true;
            RSR_TUT_CONTROL("reinterface.tools.last_report");
            ImGui::EndPopup();
        }
        float leftEnd = toolsRight;
        if (!start)
        {
            const float ruleX = leftEnd;
            rui_look::fill({ruleX, bar.y + 10 * s1}, {ruleX + s1, bar.y + barHeight - 10 * s1}, rui_look::kFieldLine);
            const std::string title = v.mode == 0 ? str(v.project, "name")
                                                  : (v.nativePath.empty() ? std::string("No game RUI open")
                                                                          : path_text(path_utf8(v.nativePath).filename()));
            const std::string unsaved = v.mode == 0 && v.dirty ? "unsaved" : "";
            const float modesWidth = rui_tabs_width();
            const auto mono = rui_look::type(rui_look::Face::Mono, 17), fine = rui_look::type(rui_look::Face::Body, 16);
            const float titleX = ruleX + 13 * s1, titleWidth = rui_look::width(mono, title),
                        unsavedWidth = unsaved.empty() ? 0.f : 10 * s1 + rui_look::width(fine, unsaved);
            ImGui::SetCursorScreenPos({titleX, bar.y});
            ImGui::Dummy({titleWidth + unsavedWidth, barHeight});
            RSR_TUT_TARGET("reinterface.title");
            rui_look::text(mono, {titleX, bar.y}, barHeight, rui_look::kSideText, title);
            if (!unsaved.empty())
                rui_look::text(fine, {titleX + titleWidth + 10 * s1, bar.y}, barHeight, rui_look::kGold, unsaved);
            const ImVec2 switchAt =
                inBar(std::max(titleX + titleWidth + unsavedWidth + 12 * s1, bar.x + (lineWidth - modesWidth) * .5f), 36 * s1);
            float modeX = 0;
            const int tab = rui_tabs(switchAt, v.mode, modeX);
            if (tab == kRuiPrompts)
                switch_module(s, rsr::ui::Module::ReConnect);
            else if (tab >= 0)
                v.mode = tab;
            leftEnd = modeX;
            if (!is_native_rui_project(v.nativeProject) && v.stage.items.empty())
                v.nativeView = 0;
            else if (v.mode == 2)
            {
                const char *views[] = {"Edit", "Live"};
                const char *help[] = {"Edit the RUI and its image layers.",
                                      "Play the RUI as the game runs it, alone or with others."};
                ImGui::SetCursorScreenPos(inBar(modeX + 16 * s1, rsr::ui::met().icon_button));
                rsr::ui::segmented("native-view", &v.nativeView, views, 2, nullptr, help);
                leftEnd = ImGui::GetItemRectMax().x;
            }
        }
        const float testWidth = rui_look::icon_text_width(rsr::ui::Icon::None, "Test in game", false),
                    buildWidth = rui_look::icon_text_width(rsr::ui::Icon::Upload, "Build", true) + 20 * s1;
        const float rightX = std::max(leftEnd + 12 * s1, bar.x + lineWidth - 12 * s1 - testWidth - 8 * s1 - buildWidth);
        const bool canTest = !start && v.nativeBundle.IsObject();
        ImGui::BeginDisabled(!canTest);
        if (rui_look::tool("Test in game", rsr::ui::Icon::None, "Test in game", inBar(rightX, 36 * s1), rui_look::kDark,
                           testWidth))
        {
            v.mode = 2;
            v.openSquirrel = true;
        }
        RSR_TUT_TARGET("reinterface.test_in_game");
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("%s", canTest ? "Console commands and test values for the last build."
                                    : start ? "Open or make an interface first."
                                            : "Choose Build, then Build for the game, in Game RUI first.");
        const ImVec2 buildAt = inBar(rightX + testWidth + 8 * s1, 36 * s1);
        ImGui::BeginDisabled(start);
        if (rui_look::tool("Build", rsr::ui::Icon::Upload, "Build", buildAt, rui_look::kOn, buildWidth))
            ImGui::OpenPopup("rui-build-menu");
        RSR_TUT_CONTROL("reinterface.build");
        ImGui::EndDisabled();
        rsr::ui::draw_icon(rui_look::dl(), rsr::ui::Icon::ChevronDown,
                           {buildAt.x + buildWidth - 14 * s1, buildAt.y + 18 * s1}, 16 * s1, rui_look::kCyanInk);
        if (RSR_TUT_DO("reinterface.open_build_menu")) ImGui::OpenPopup("rui-build-menu");
        RSR_TUT_STATE("reinterface.build_menu_open", ImGui::IsPopupOpen("rui-build-menu"));
        if (ImGui::BeginPopup("rui-build-menu"))
        {
            if (v.mode == 0)
            {
                const auto *built = v.preview.HasMember("preview_layers") ? &v.preview["preview_layers"] : nullptr;
                const bool images = built && std::any_of(built->Begin(), built->End(), [](const V &item) {
                                        return str(item, "kind") == "image" && flag(item, "visible");
                                    });
                if (ImGui::MenuItem("Export Apex images...", nullptr, false, images && !v.imageExport.valid()))
                    v.requestImageExport = true;
                RSR_TUT_TARGET("reinterface.build.export_images");
                if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("%s",
                                      images ? "Export the visible pictures with a script that shows them in Apex Season 3."
                                             : "Add a visible image layer first.");
            }
            else
            {
                const bool nativeOpen = is_native_rui_project(v.nativeProject);
                if (ImGui::MenuItem("Build for the game..."))
                {
                    v.mode = 2;
                    v.nativeRequest = "bundle";
                }
                RSR_TUT_TARGET("nativerui.build.bundle");
                if (ImGui::MenuItem("Build the package only...", nullptr, false, nativeOpen && v.nativeImages.layers.empty()))
                {
                    v.mode = 2;
                    v.nativeRequest = "recompile";
                }
                RSR_TUT_TARGET("nativerui.build.recompile");
                if (nativeOpen && !v.nativeImages.layers.empty() &&
                    ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                    ImGui::SetTooltip("A RUI with added pictures needs Build for the game.");
                if (ImGui::MenuItem("Placement script...", nullptr, false, nativeOpen))
                {
                    v.mode = 2;
                    v.nativeRequest = "placement";
                }
                RSR_TUT_TARGET("nativerui.build.placement");
                if (ImGui::MenuItem("C++ code template...", nullptr, false, nativeOpen))
                {
                    v.mode = 2;
                    v.nativeRequest = "callback";
                }
                RSR_TUT_TARGET("nativerui.build.callback");
            }
            ImGui::EndPopup();
        }
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
        rui_look::advance(bar, {lineWidth, barHeight});
        ImGui::PopStyleVar();
    }
    // Toolbar actions now come from the File and Build menus and the panels.
    auto request = [&](const char *id) {
        if (busy || v.nativeRequest != id)
            return false;
        v.nativeRequest.clear();
        return true;
    };
    // Choosing a RUI of a game package, from the start page or with a game RUI open.
    const auto widgetCatalog = [&] {
        if (request("browse"))
        {
            v.widgetPackage.clear();
            v.openWidgets = true;
        }
        if (v.openWidgets)
        {
            ImGui::OpenPopup("Game RUI list");
            v.openWidgets = false;
        }
        const bool browsing = ImGui::BeginPopupModal("Game RUI list", nullptr, ImGuiWindowFlags_AlwaysAutoResize);
        RSR_TUT_STATE("nativerui.widgets_open", browsing);
        if (browsing)
        {
            RSR_TUT_TARGET_WINDOW("nativerui.widgets");
            std::vector<RuiWidgetRow> listed;
            std::string note;
            if (!v.widgetPackage.empty())
            {
                if (v.nativeWidgets.IsArray())
                    for (const auto &widget : v.nativeWidgets.GetArray())
                        listed.push_back(rui_widget_row(str(widget, "name"), str(widget, "guid"), v.widgetPackage));
            }
            else
            {
                // The index of the installed games knows every RUI and its package.
                const auto status = installed_asset_index_status();
                std::string why;
                const auto installed = installed_asset_index(&why);
                if (v.widgetLoad.valid() && v.widgetLoad.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    try
                    {
                        v.widgetRows = v.widgetLoad.get();
                        v.widgetError.clear();
                    }
                    catch (const std::exception &cause)
                    {
                        v.widgetError = cause.what();
                    }
                if (installed && !v.widgetLoad.valid() && v.widgetRowsVersion != status.version)
                {
                    v.widgetRowsVersion = status.version;
                    v.widgetLoad = std::async(std::launch::async, [installed] { return installed_rui_widgets(*installed); });
                }
                if (!installed)
                    note = !why.empty()     ? "The installed games could not be read: " + why
                           : status.total ? "Reading game files: " + std::to_string(status.done) + " of " +
                                                std::to_string(status.total)
                                          : std::string("Reading game files");
                else if (v.widgetLoad.valid() && v.widgetRows.empty())
                    note = "Looking up the RUI of the installed games";
                else if (!v.widgetError.empty())
                    note = v.widgetError;
                else if (v.widgetRows.empty())
                    note = "No RUI was found in the installed games.";
            }
            const auto &rows = v.widgetPackage.empty() ? v.widgetRows : listed;
            const float em = ImGui::GetFontSize();
            ImGui::TextUnformatted(v.widgetPackage.empty() ? "RUI of the installed games" : v.widgetPackage.c_str());
            ImGui::SetNextItemWidth(em * 30);
            ImGui::InputTextWithHint("##widget-filter", "Filter by name or package", &v.widgetFilter);
            const auto query = lower(v.widgetFilter);
            std::vector<const RuiWidgetRow *> matches;
            for (const auto &row : rows)
                if (row.search.find(query) != std::string::npos)
                    matches.push_back(&row);
            const RuiWidgetRow *chosen = nullptr;
            ImGui::BeginChild("catalog-widgets", {em * 48, em * 24},
                              ImGuiChildFlags_Borders | ImGuiChildFlags_ResizeX | ImGuiChildFlags_ResizeY);
            if (!note.empty())
                ImGui::TextWrapped("%s", note.c_str());
            if (!matches.empty() &&
                ImGui::BeginTable("widgets", 3, ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_RowBg))
            {
                ImGui::TableSetupScrollFreeze(0, 1);
                ImGui::TableSetupColumn("Widget", ImGuiTableColumnFlags_WidthStretch, 3.f);
                ImGui::TableSetupColumn("Game", ImGuiTableColumnFlags_WidthStretch, 1.f);
                ImGui::TableSetupColumn("Package", ImGuiTableColumnFlags_WidthStretch, 2.f);
                ImGui::TableHeadersRow();
                ImGuiListClipper clipper;
                clipper.Begin(int(matches.size()));
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i)
                    {
                        const auto &row = *matches[std::size_t(i)];
                        ImGui::PushID(i);
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        if (ImGui::Selectable(row.name.c_str(), false, ImGuiSelectableFlags_SpanAllColumns))
                            chosen = &row;
                        if (ImGui::IsItemHovered())
                            ImGui::SetTooltip("%s", row.package.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(row.game.c_str());
                        ImGui::TableNextColumn();
                        ImGui::TextUnformatted(row.file.c_str());
                        ImGui::PopID();
                    }
                ImGui::EndTable();
            }
            ImGui::EndChild();
            if (chosen)
                try
                {
                    v.inspectorAction = "decompile";
                    decompileNative({"rui", "decompile", chosen->package, "--asset", chosen->guid});
                    ImGui::CloseCurrentPopup();
                }
                catch (const std::exception &cause)
                {
                    v.status = cause.what();
                }
            if (rui_button("Other package..."))
                if (const auto path = pick(); !path.empty())
                {
                    if (lower(path_text(path_utf8(path).extension())) != ".rpak")
                        v.status = "Choose a game package (.rpak).";
                    else if (listPackage(path))
                        ImGui::CloseCurrentPopup();
                }
            if (!v.widgetPackage.empty())
            {
                ImGui::SameLine();
                if (rui_button("Installed games"))
                    v.widgetPackage.clear();
            }
            ImGui::SameLine();
            if (rui_button("Close"))
                ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    };
    {
        if (start)
        {
            using rui_start::Choice;
            v.startPictures.poll(device, s.python);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
            ImGui::BeginChild("start", {0, -ImGui::GetFrameHeightWithSpacing() - 6.f}, ImGuiChildFlags_None,
                              ImGuiWindowFlags_HorizontalScrollbar);
            ImGui::PopStyleVar();
            const auto choice = rui_start::page(v.startPictures, !busy);
            ImGui::EndChild();
            if (choice == Choice::NewWidget)
                newWidget();
            else if (choice == Choice::OpenWidget)
            {
                if (const auto path = pick(); !path.empty())
                    openProject(path);
            }
            else if (choice == Choice::Tools)
                v.openTools = true;
            else if (choice != Choice::None)
            {
                v.openFor = choice == Choice::PlaceGame ? 0 : choice == Choice::WatchGame ? 1 : -1;
                v.nativeRequest = "browse";
            }
            ImGui::BeginDisabled(busy);
            widgetCatalog();
            ImGui::EndDisabled();
        }
        else if (v.mode == 0)
        {
            if (v.selectTab == 0)
                v.selectTab = -1;
            // Keep the selection set consistent with the primary layer that other code assigns directly.
            if (v.layer < 0)
                v.selection.clear();
            else if (!v.selection.count(v.layer))
                v.selection = {v.layer};
            if (v.project.HasMember("layers"))
                for (auto it = v.selection.begin(); it != v.selection.end();)
                    it = *it >= int(v.project["layers"].Size()) ? v.selection.erase(it) : std::next(it);
            auto selectLayer = [&](int index, bool additive) {
                v.argument = -1;
                if (index < 0)
                {
                    if (!additive)
                    {
                        v.layer = -1;
                        v.selection.clear();
                    }
                    return;
                }
                if (!additive)
                {
                    v.layer = index;
                    v.selection = {index};
                    return;
                }
                if (v.selection.count(index))
                {
                    v.selection.erase(index);
                    if (v.layer == index)
                        v.layer = v.selection.empty() ? -1 : *v.selection.rbegin();
                }
                else
                {
                    v.selection.insert(index);
                    v.layer = index;
                }
            };
            {
                const bool settled = !busy && !v.awaiting && !v.previewDeferred && v.dragLayer < 0 && !ImGui::IsAnyItemActive() && v.project.IsObject();
                if (settled)
                {
                    if (v.path != v.historyPath)
                    {
                        // A different file starts a fresh history.
                        v.undoStack.clear();
                        v.redoStack.clear();
                        v.historyPath = v.path;
                        v.historyCurrent = json(v.project);
                        v.historyRestoring = false;
                    }
                    else if (v.historyRestoring)
                    {
                        // The worker may normalise a restored snapshot; adopt its result without recording it.
                        v.historyCurrent = json(v.project);
                        v.historyRestoring = false;
                    }
                    else if (auto now = json(v.project); now != v.historyCurrent)
                    {
                        if (!v.historyCurrent.empty())
                            v.undoStack.push_back(std::move(v.historyCurrent));
                        v.redoStack.clear();
                        v.historyCurrent = std::move(now);
                    }
                }
                const auto &io = ImGui::GetIO();
                if (!io.WantTextInput && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
                {
                    if (rsr::keys::pressed("rui.undo", true))
                        v.historyRequest = -1;
                    else if (rsr::keys::pressed("rui.redo", true))
                        v.historyRequest = 1;
                }
                if (v.historyRequest && settled)
                {
                    auto &from = v.historyRequest < 0 ? v.undoStack : v.redoStack;
                    auto &to = v.historyRequest < 0 ? v.redoStack : v.undoStack;
                    if (!from.empty())
                    {
                        to.push_back(v.historyCurrent);
                        v.historyCurrent = std::move(from.back());
                        from.pop_back();
                        v.historyRestoring = true;
                        v.layer = v.argument = -1;
                        editWidget(v.historyCurrent);
                        v.status = v.historyRequest < 0 ? "Undo" : "Redo";
                    }
                    else
                        v.status = v.historyRequest < 0 ? "Nothing to undo" : "Nothing to redo";
                    v.historyRequest = 0;
                }
            }
            if (!busy && s.focusFrames == 0 && !droppedImage.empty() &&
                !ImGui::IsPopupOpen(propertiesPopup, ImGuiPopupFlags_None))
            {
                auto source = std::move(droppedImage);
                droppedImage.clear();
                v.spawnAt = ImGui::GetMousePos(); // a dropped file goes where it was let go
                openImageLayer(source);
                v.spawnAt.reset();
            }
            const auto *previewLayers = v.preview.HasMember("preview_layers") ? &v.preview["preview_layers"] : nullptr;
            const bool hasImages =
                previewLayers && std::any_of(previewLayers->Begin(), previewLayers->End(), [](const V &item) {
                    return str(item, "kind") == "image" && flag(item, "visible");
                });
            const bool exportImages = std::exchange(v.requestImageExport, false) && hasImages && !v.imageExport.valid();
            // GUI capture target, sized from the variable itself (queried only when a capture is configured).
            std::wstring captureTarget;
            if (rsr::env_setting_w(L"RSR_GUI_CAPTURE_PATH", nullptr, 0))
                if (const DWORD size = rsr::env_setting_w(L"RSR_GUI_CAPTURE_RUI_ATLAS", nullptr, 0))
                {
                    captureTarget.resize(size);
                    const DWORD length = rsr::env_setting_w(L"RSR_GUI_CAPTURE_RUI_ATLAS", captureTarget.data(), size);
                    captureTarget.resize(length < size ? length : 0);
                }
            if (exportImages || (!captureTarget.empty() && hasImages && v.status == "Preview updated" &&
                                 !v.imageExport.valid()))
            {
                try
                {
                    const auto parent = !captureTarget.empty() ? fs::path(captureTarget) : path_utf8(pick(true));
                    if (!parent.empty())
                    {
                        std::vector<RuiHudImage> layers;
                        for (const auto &layer : previewLayers->GetArray())
                        {
                            if (str(layer, "kind") != "image" || !flag(layer, "visible"))
                                continue;
                            const auto &b = layer["bounds"];
                            layers.push_back({imagePath(str(layer, "image_path")),
                                              {b[0].GetDouble(), b[1].GetDouble(), b[2].GetDouble(), b[3].GetDouble()},
                                              str(layer, "color")});
                        }
                        auto title = str(v.project, "name");
                        auto identity = json(v.project);
                        const auto width = v.preview["width"].GetDouble(), height = v.preview["height"].GetDouble();
                        v.imageExport = std::async(std::launch::async, [parent, title = std::move(title),
                                                                        identity = std::move(identity), width, height,
                                                                        layers = std::move(layers)] {
                            return rsr::job_log::run("reinterface", "export the images of " + title, nullptr, [&] {
                                rsr::job_log::step("Export images");
                                return export_rui_hud_images(parent, title, identity, width, height, layers);
                            });
                        });
                        v.status = "Exporting Apex images...";
                    }
                }
                catch (const std::exception &error)
                {
                    v.status = std::string("Image export failed. ") + error.what();
                }
            }
            ImGui::BeginChild("widget-workspace", {0, -ImGui::GetFrameHeightWithSpacing() - 6.f});
            const ImVec2 workspace = ImGui::GetContentRegionAvail();
            const float paneGap = 0.f; // the panels join
            const float s1 = rui_look::sc();
            const auto panes = rsr::ui::pane_sides(
                ImGui::GetCursorScreenPos(), workspace,
                {"nativerui.widget.list", workspace.x * .25f, rsr::ui::pane_list_least()},
                {"nativerui.widget.properties", workspace.x * .25f, rsr::ui::pane_form_least()},
                rsr::ui::pane_form_least(), paneGap);
            rui_look::ground({panes.first, 0}, true);
            std::optional<rui_look::Panel> look(std::in_place, true);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {16 * s1, 16 * s1});
            ImGui::BeginChild("outliner", {panes.first, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();
            RSR_TUT_TARGET_WINDOW("reinterface.outliner");
            auto addShape = [&]() {
                J draft;
                draft.CopyFrom(v.project, draft.GetAllocator());
                J item;
                item.Parse(R"({"name":"Shape","kind":"rectangle","anchor":"center","x":0,"y":0,"width":100,)"
                           R"("height":40,"color":"#FFFFFF","text":"","font_size":32,"align":"left","visible":true})");
                setText(item, "name", "Shape " + std::to_string(draft["layers"].Size() + 1), item.GetAllocator());
                placeNewLayer(item);
                V added;
                added.CopyFrom(item, draft.GetAllocator());
                draft["layers"].PushBack(added, draft.GetAllocator());
                v.layer = int(draft["layers"].Size()) - 1;
                v.argument = -1;
                editWidget(json(draft));
            };
            auto addArgument = [&]() {
                J draft;
                draft.CopyFrom(v.project, draft.GetAllocator());
                auto &rows = draft["arguments"];
                std::string name;
                for (unsigned n = rows.Size() + 1;; ++n)
                {
                    name = "arg" + std::to_string(n);
                    if (std::none_of(rows.Begin(), rows.End(), [&](const V &row) { return str(row, "name") == name; }))
                        break;
                }
                J item;
                item.Parse(R"({"name":"arg","kind":"float","default":0.0})");
                setText(item, "name", name, item.GetAllocator());
                V added;
                added.CopyFrom(item, draft.GetAllocator());
                rows.PushBack(added, draft.GetAllocator());
                v.argument = int(rows.Size()) - 1;
                v.layer = -1;
                editWidget(json(draft));
                RSR_TUT_EVENT("reinterface.argument_added");
            };
            auto addText = [&]() {
                directEdit();
                auto &list = v.project["layers"];
                v.argument = -1;
                J item;
                item.Parse(R"({"name":"Text","kind":"text","anchor":"center","x":0,"y":0,"width":400,"height":80,)"
                           R"("color":"#FFFFFF","text":"SAMPLE TEXT","font_size":36,"align":"center","visible":true})");
                setText(item, "name", "Text " + std::to_string(list.Size() + 1), item.GetAllocator());
                placeNewLayer(item);
                v.layer = int(list.Size());
                V added;
                added.CopyFrom(item, v.project.GetAllocator());
                list.PushBack(added, v.project.GetAllocator());
                if (v.preview.HasMember("preview_layers") && !v.unchecked)
                {
                    auto &allocator = v.preview.GetAllocator();
                    V rendered;
                    rendered.CopyFrom(item, allocator);
                    rendered.AddMember("rendered_text", V("SAMPLE TEXT", allocator), allocator);
                    const double w = item["width"].GetDouble(), h = item["height"].GetDouble();
                    const double x = (v.project["width"].GetDouble() - w) * .5 + item["x"].GetDouble(),
                                 y = (v.project["height"].GetDouble() - h) * .5 + item["y"].GetDouble();
                    V bounds(rapidjson::kArrayType);
                    for (double value : {x, y, x + w, y + h})
                        bounds.PushBack(value, allocator);
                    rendered.AddMember("bounds", bounds, allocator);
                    v.preview["preview_layers"].PushBack(rendered, allocator);
                    v.status = "Text added.";
                }
                else
                    requestPreview();
            };
            // Canvas row: selecting it (or clicking empty canvas, or Escape) shows the canvas settings.
            const bool canvasChosen = v.layer < 0 && v.argument < 0;
            const ImVec2 canvasRow = ImGui::GetCursorScreenPos();
            const float canvasRowWidth = ImGui::GetContentRegionAvail().x;
            if (rui_look::area("Canvas", canvasRow, {canvasRow.x + canvasRowWidth, canvasRow.y + 40 * s1}))
            {
                v.layer = -1;
                v.argument = -1;
            }
            RSR_TUT_CONTROL("reinterface.canvas_row");
            tip("Canvas size, background, duration and looping. "
                "Clicking empty canvas or pressing Escape also selects it.");
            {
                const ImVec2 end{canvasRow.x + canvasRowWidth, canvasRow.y + 40 * s1};
                const ImU32 ink = canvasChosen ? rui_look::kCyanInk : rui_look::kWhite;
                rui_look::fill(canvasRow, end,
                               canvasChosen               ? rui_look::kCyan
                               : ImGui::IsItemHovered() ? rui_look::kToolHover
                                                          : rui_look::kTool,
                               5 * s1);
                rsr::ui::draw_icon(rui_look::dl(), rsr::ui::Icon::Gear, rui_look::at(canvasRow, 22, 20), 20 * s1, ink);
                const auto body = rui_look::type(rui_look::Face::Body, 17);
                const auto size = text(v.project, "width") + " x " + text(v.project, "height");
                const float sizeX = end.x - 12 * s1 - rui_look::width(body, size);
                rui_look::text_within(rui_look::type(rui_look::Face::Semi, 19), {canvasRow.x + 40 * s1, canvasRow.y},
                                      40 * s1, sizeX - 8 * s1, ink, "Canvas");
                rui_look::text(body, {sizeX, canvasRow.y}, 40 * s1, canvasChosen ? ink : rui_look::kSteelText, size);
            }
            if (ImGui::IsKeyPressed(ImGuiKey_Escape) && !ImGui::IsAnyItemActive() &&
                !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
            {
                v.layer = -1;
                v.argument = -1;
            }
            // Blender-style delete: Delete removes the selection, X asks first.
            {
                const bool typing = ImGui::GetIO().WantTextInput || ImGui::IsAnyItemActive();
                const bool hasLayer = v.layer >= 0 && v.layer < int(v.project["layers"].Size());
                const bool hasArgument =
                    !hasLayer && v.argument >= 0 && v.argument < int(v.project["arguments"].Size());
                auto selectedLayers = [&]() {
                    return std::vector<int>(v.selection.begin(), v.selection.end());
                };
                auto deleteSelection = [&]() {
                    J draft;
                    draft.CopyFrom(v.project, draft.GetAllocator());
                    auto &rows = draft[hasLayer ? "layers" : "arguments"];
                    std::vector<int> doomed = hasLayer ? selectedLayers() : std::vector<int>{v.argument};
                    const auto first = str(rows[doomed.front()], "name");
                    for (auto it = doomed.rbegin(); it != doomed.rend(); ++it)
                    {
                        const auto key = str(rows[*it], "name");
                        if (!hasLayer && v.overrides.HasMember(key.c_str()))
                            v.overrides.RemoveMember(key.c_str());
                        rows.Erase(rows.Begin() + *it);
                    }
                    v.layer = v.argument = -1;
                    editWidget(json(draft));
                    RSR_TUT_EVENT("reinterface.deleted");
                    v.status =
                        doomed.size() > 1 ? "Deleted " + std::to_string(doomed.size()) + " layers" : "Deleted " + first;
                };
                // Insert a copy into `draft` at `at`, named Blender-style "name.001" when the name is taken.
                auto insertInto = [&](J &draft, const V &source, bool layer, int at, bool nudge) {
                    auto &alloc = draft.GetAllocator();
                    const char *listKey = layer ? "layers" : "arguments";
                    if (!draft.HasMember(listKey))
                        draft.AddMember(V(listKey, alloc), V(rapidjson::kArrayType), alloc);
                    auto &rows = draft[listKey];
                    std::set<std::string> taken;
                    for (const auto &row : rows.GetArray())
                        taken.insert(str(row, "name"));
                    auto base = str(source, "name");
                    if (const auto dot = base.rfind('.');
                        dot != std::string::npos && dot + 4 == base.size() &&
                        std::all_of(base.begin() + dot + 1, base.end(), [](char c) { return c >= '0' && c <= '9'; }))
                        base.resize(dot);
                    std::string name = taken.count(str(source, "name")) ? std::string() : str(source, "name");
                    for (int n = 1; name.empty() || taken.count(name); ++n)
                    {
                        char suffix[8];
                        std::snprintf(suffix, sizeof suffix, ".%03d", n);
                        name = base + suffix;
                    }
                    V copy;
                    copy.CopyFrom(source, alloc);
                    if (copy.HasMember("name"))
                        copy["name"].SetString(name.c_str(), alloc);
                    else
                        copy.AddMember("name", V(name.c_str(), alloc), alloc);
                    if (layer && nudge)
                        for (auto key : {"x", "y"})
                            if (copy.HasMember(key) && copy[key].IsNumber())
                                copy[key].SetDouble(copy[key].GetDouble() + 10.);
                    at = std::clamp(at, 0, int(rows.Size()));
                    rows.PushBack(copy, alloc);
                    for (int i = int(rows.Size()) - 1; i > at; --i)
                        rows[i].Swap(rows[i - 1]);
                    return name;
                };
                // Insert several items after `after` (or at the end) and select them.
                auto insertItems = [&](const std::vector<const V *> &items, bool layer, int after, bool nudge,
                                       const char *verb) {
                    J draft;
                    draft.CopyFrom(v.project, draft.GetAllocator());
                    const int size = draft.HasMember(layer ? "layers" : "arguments")
                                         ? int(draft[layer ? "layers" : "arguments"].Size())
                                         : 0;
                    const int start = after >= 0 && after < size ? after + 1 : size;
                    std::string last;
                    for (size_t k = 0; k < items.size(); ++k)
                        last = insertInto(draft, *items[k], layer, start + int(k), nudge);
                    if (layer)
                    {
                        v.argument = -1;
                        v.selection.clear();
                        for (size_t k = 0; k < items.size(); ++k)
                            v.selection.insert(start + int(k));
                        v.layer = start + int(items.size()) - 1;
                    }
                    else
                    {
                        v.argument = start + int(items.size()) - 1;
                        v.layer = -1;
                    }
                    editWidget(json(draft));
                    v.status = std::string(verb) + (items.size() > 1 ? " " + std::to_string(items.size()) +
                                                                           (layer ? " layers" : " arguments")
                                                                     : " " + last);
                };
                auto duplicateSelection = [&]() {
                    std::vector<const V *> items;
                    if (hasLayer)
                        for (int index : selectedLayers())
                            items.push_back(&v.project["layers"][index]);
                    else
                        items.push_back(&v.project["arguments"][v.argument]);
                    insertItems(items, hasLayer, hasLayer ? *v.selection.rbegin() : v.argument, true, "Duplicated");
                    RSR_TUT_EVENT("reinterface.duplicated");
                };
                if (!busy && rsr::ui::tutorial::in_workspace(path_utf8(v.path)) && RSR_TUT_DO("reinterface.duplicate")) duplicateSelection();
                // Clipboard uses the system clipboard with a tagged JSON wrapper, so copies survive between widgets.
                constexpr const char *clipboardSchema = "reinterface-widget-item-v1";
                auto copySelection = [&]() {
                    J clip;
                    clip.SetObject();
                    auto &alloc = clip.GetAllocator();
                    clip.AddMember("schema", V(clipboardSchema, alloc), alloc);
                    clip.AddMember("kind", V(hasLayer ? "layer" : "argument", alloc), alloc);
                    V items(rapidjson::kArrayType);
                    std::vector<int> picked = hasLayer ? selectedLayers() : std::vector<int>{v.argument};
                    for (int index : picked)
                    {
                        V item;
                        item.CopyFrom(v.project[hasLayer ? "layers" : "arguments"][index], alloc);
                        items.PushBack(item, alloc);
                    }
                    clip.AddMember("items", items, alloc);
                    ImGui::SetClipboardText(json(clip).c_str());
                    v.status = picked.size() > 1 ? "Copied " + std::to_string(picked.size()) + " layers"
                                                 : "Copied " + str(clip["items"][0], "name");
                };
                auto pasteClipboard = [&]() {
                    const char *text = ImGui::GetClipboardText();
                    J clip;
                    if (text)
                        clip.Parse(text);
                    std::vector<const V *> items;
                    if (text && !clip.HasParseError() && clip.IsObject() && str(clip, "schema") == clipboardSchema)
                    {
                        if (clip.HasMember("items") && clip["items"].IsArray())
                            for (const auto &item : clip["items"].GetArray())
                                if (item.IsObject())
                                    items.push_back(&item);
                        if (clip.HasMember("item") && clip["item"].IsObject())
                            items.push_back(&clip["item"]);
                    }
                    if (items.empty())
                    {
                        v.status = "Clipboard has no ReInterface layer or argument";
                        return;
                    }
                    const bool layer = str(clip, "kind") == "layer";
                    const int after = layer ? (hasLayer ? *v.selection.rbegin() : -1) : (hasArgument ? v.argument : -1);
                    insertItems(items, layer, after, layer && hasLayer, "Pasted");
                };
                if (std::exchange(v.deleteRequest, false) && !busy && (hasLayer || hasArgument))
                    deleteSelection();
                else if (!busy && !typing && (hasLayer || hasArgument) &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
                {
                    if (rsr::keys::pressed("rui.delete"))
                        deleteSelection();
                    else if (rsr::keys::pressed("rui.duplicate"))
                        duplicateSelection();
                    else if (rsr::keys::pressed("rui.copy"))
                        copySelection();
                }
                if (!busy && !typing && (rsr::keys::pressed("rui.paste") || v.pasteRequest) &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
                {
                    v.pasteRequest = false;
                    pasteClipboard();
                }
            }
            const auto addMenu = [&] {
                if (ImGui::BeginPopup("add-layer"))
                {
                    if (ImGui::MenuItem("Shape"))
                        addShape();
                    RSR_TUT_CONTROL("reinterface.add_layer.shape");
                    if (ImGui::MenuItem("Text"))
                        addText();
                    RSR_TUT_CONTROL("reinterface.add_layer.text");
                    if (ImGui::MenuItem("Image..."))
                    {
                        const auto picked = pick();
                        if (!picked.empty())
                            openImageLayer(picked);
                    }
                    RSR_TUT_TARGET("reinterface.add_layer.image");
                    ImGui::EndPopup();
                }
            };
            for (bool arguments : {false, true})
            {
                ImGui::PushID(arguments ? "arguments" : "layers");
                auto &list = v.project[arguments ? "arguments" : "layers"];
                auto &selected = arguments ? v.argument : v.layer;
                const ImVec2 plus = rui_look::heading(arguments ? "Arguments" : "Layers");
                RSR_TUT_TARGET_N("reinterface.header.", arguments ? "Arguments" : "Layers");
                const ImVec2 below = ImGui::GetCursorScreenPos();
                ImGui::BeginDisabled(busy);
                if (rui_look::tool("+", rsr::ui::Icon::Plus, {}, plus, rui_look::kDark, 36 * s1, 32))
                {
                    if (arguments)
                        addArgument();
                    else
                        ImGui::OpenPopup("add-layer");
                }
                RSR_TUT_CONTROL_N("reinterface.add.", arguments ? "Arguments" : "Layers");
                if (!arguments && RSR_TUT_DO("reinterface.open_add_layer")) ImGui::OpenPopup("add-layer");
                ImGui::EndDisabled();
                tip(arguments ? "Add an argument. Arguments feed text placeholders and animation expressions."
                              : "Add a shape, text or image layer.");
                if (!arguments)
                    addMenu();
                ImGui::SetCursorScreenPos(below);
                if (list.Empty())
                    ImGui::TextDisabled(arguments ? "None yet" : "Press + to add a layer");
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {8 * s1, (arguments ? 6 : 8) * s1});
                float above = 0; // bottom of the row before
                int toggleAt = -1, removeAt = -1, moveFrom = -1, moveTo = -1, resetAt = -1;
                for (unsigned i = 0; i < list.Size(); ++i)
                {
                    ImGui::PushID(int(i));
                    const auto name = str(list[i], "name");
                    const bool chosen = arguments ? selected == int(i) : v.selection.count(int(i)) > 0;
                    const auto row = rui_look::row("##row", arguments ? 44.f : 56.f, arguments ? 0.f : 12.f, chosen);
                    if (row.pressed)
                    {
                        if (arguments)
                        {
                            selected = int(i);
                            v.layer = -1;
                        }
                        else
                            selectLayer(int(i), ImGui::GetIO().KeyShift);
                    }
                    RSR_TUT_CONTROL_N("reinterface.row.", name);
                    tip(arguments ? "Click to edit in the properties panel. Right-click for more actions."
                                  : "Click to edit in the properties panel. Shift-click to add to the selection. "
                                    "Right-click for more actions.");
                    if (ImGui::BeginPopupContextItem("row-actions"))
                    {
                        RSR_TUT_TARGET_WINDOW("reinterface.row_menu");
                        if (!arguments)
                        {
                            if (ImGui::MenuItem("Move up", nullptr, false, i > 0))
                            {
                                moveFrom = int(i);
                                moveTo = int(i) - 1;
                            }
                            if (ImGui::MenuItem("Move down", nullptr, false, i + 1 < list.Size()))
                            {
                                moveFrom = int(i);
                                moveTo = int(i) + 1;
                            }
                        }
                        else if (ImGui::MenuItem("Reset preview value", nullptr, false,
                                                 v.overrides.HasMember(name.c_str())))
                            resetAt = int(i);
                        if (ImGui::MenuItem("Delete"))
                            removeAt = int(i);
                        ImGui::EndPopup();
                    }
                    if (!arguments)
                    {
                        if (i)
                            rui_look::rods({row.a.x, above}, {row.b.x, row.a.y});
                        const ImVec2 picture = rui_look::at(row.a, 4, 4);
                        drawThumb(int(i), picture, rui_look::at(picture, 84, 48));
                        rui_look::row_names(row, 100, 48, name, str(list[i], "kind"), chosen);
                        const bool visible = flag(list[i], "visible");
                        if (rui_look::row_icon("##visible", row, 40, visible ? rsr::ui::Icon::Eye : rsr::ui::Icon::EyeOff,
                                               chosen))
                            toggleAt = int(i);
                        RSR_TUT_CONTROL_N("reinterface.visible.", name);
                        tip("Show or hide this layer.");
                    }
                    else
                    {
                        const auto value = v.overrides.HasMember(name.c_str()) ? text(v.overrides, name.c_str())
                                                                               : text(list[i], "default");
                        const ImVec2 cell{row.b.x - 104 * s1, row.a.y + 6 * s1}, cellEnd{row.b.x - 8 * s1, row.b.y - 6 * s1};
                        rui_look::row_names(row, 12, 112, name, str(list[i], "kind"), chosen);
                        rui_look::fill(cell, cellEnd, rui_look::kInk);
                        if (str(list[i], "kind") == "color")
                            rui_look::fill(rui_look::at(cell, 12, 6), {cellEnd.x - 12 * s1, cellEnd.y - 6 * s1}, hex(value));
                        else
                            rui_look::text_within(rui_look::type(rui_look::Face::Saira, 19), {cell.x + 8 * s1, cell.y},
                                                  cellEnd.y - cell.y, cellEnd.x - 6 * s1, rui_look::kWhite, value);
                    }
                    above = row.b.y;
                    rui_look::advance(row.a, {row.b.x - row.a.x, row.b.y - row.a.y});
                    ImGui::PopID();
                }
                ImGui::PopStyleVar();
                if (!busy && (toggleAt >= 0 || removeAt >= 0 || moveFrom >= 0))
                {
                    J draft;
                    draft.CopyFrom(v.project, draft.GetAllocator());
                    auto &rows = draft[arguments ? "arguments" : "layers"];
                    if (toggleAt >= 0)
                    {
                        auto &row = rows[toggleAt];
                        const bool visible = !flag(row, "visible");
                        if (row.HasMember("visible"))
                            row["visible"].SetBool(visible);
                        else
                            row.AddMember("visible", visible, draft.GetAllocator());
                    }
                    if (removeAt >= 0)
                    {
                        const auto key = str(rows[removeAt], "name");
                        if (arguments && v.overrides.HasMember(key.c_str()))
                            v.overrides.RemoveMember(key.c_str());
                        rows.Erase(rows.Begin() + removeAt);
                        RSR_TUT_EVENT("reinterface.deleted");
                        selected = -1;
                    }
                    if (moveFrom >= 0)
                    {
                        rows[moveFrom].Swap(rows[moveTo]);
                        selected = moveTo;
                    }
                    editWidget(json(draft));
                }
                if (resetAt >= 0)
                {
                    v.overrides.RemoveMember(str(list[resetAt], "name").c_str());
                    v.panelKey.clear();
                    requestPreview();
                }
                ImGui::PopID();
            }
            ImGui::EndChild();
            look.reset();
            ImGui::SameLine(0, paneGap);
            {
                const ImVec2 at = ImGui::GetCursorScreenPos();
                rui_look::fill(at, {at.x + panes.rest, at.y + workspace.y}, rui_look::kDeep);
            }
            ImGui::BeginChild("canonical-preview", {panes.rest, 0});
            RSR_TUT_TARGET_WINDOW("reinterface.canvas_panel");
            if (v.preview.HasMember("preview_layers") && v.preview.HasMember("width") && v.preview.HasMember("height"))
            {
                float width = float(v.preview["width"].GetDouble()), height = float(v.preview["height"].GetDouble());
                const float duration = v.preview.HasMember("duration") && v.preview["duration"].IsNumber()
                                           ? float(v.preview["duration"].GetDouble())
                                           : 2.f;
                const bool loop =
                    !v.preview.HasMember("loop") || !v.preview["loop"].IsBool() || v.preview["loop"].GetBool();
                auto &play = v.playback;
                play.length = std::max(double(duration), 0.);
                play.loop = loop;
                // Space toggles playback unless a field is being typed in or a popup is open.
                if (rsr::keys::pressed("rui.play_pause") && !ImGui::IsAnyItemActive() &&
                    !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))
                    play.toggle(play.playing && play.reverse);
                play.advance(ImGui::GetIO().DeltaTime, false);
                // Marks are the keyframes of the selected layer.
                std::vector<native_rui_preview::PlaybackMark> marks;
                if (v.liveMotion.IsArray() && v.layer >= 0 && unsigned(v.layer) < v.liveMotion.Size())
                    if (const auto *tracks = native_rui_preview::field(v.liveMotion[unsigned(v.layer)], "tracks");
                        tracks && tracks->IsObject())
                    {
                        std::map<double, std::string> times;
                        for (auto track = tracks->MemberBegin(); track != tracks->MemberEnd(); ++track)
                            if (track->value.IsArray())
                                for (const auto &frame : track->value.GetArray())
                                    if (const auto *time = native_rui_preview::field(frame, "time");
                                        time && time->IsNumber())
                                    {
                                        auto &label = times[time->GetDouble()];
                                        label += (label.empty() ? "" : ", ") + std::string(track->name.GetString());
                                    }
                        for (auto &[time, label] : times)
                            marks.push_back({time, std::move(label), rsr::ui::tok().accent});
                    }
                const double timelineTime = rui_motion::localTime(play.time, duration, play.loop);
                auto avail = ImGui::GetContentRegionAvail();
                avail.y -= native_rui_preview::playback_timeline_height(avail.x, play, !marks.empty(), false);
                const auto &framedLayers = v.preview["preview_layers"];
                // Compile every layer's bindings with the current argument values (default, or
                // the preview override) so argument changes drive the canvas immediately. The framing below reads the result.
                {
                    const V empty(rapidjson::kArrayType);
                    const auto &arguments = v.preview.HasMember("arguments") && v.preview["arguments"].IsArray()
                                                ? v.preview["arguments"]
                                                : empty;
                    auto key = json(framedLayers) + json(arguments) + json(v.overrides);
                    if (key != v.liveMotionKey)
                    {
                        v.liveMotionKey = std::move(key);
                        std::map<std::string, double> numbers;
                        std::map<std::string, std::string> colors;
                        for (const auto &entry : arguments.GetArray())
                        {
                            const auto name = str(entry, "name"), kind = str(entry, "kind");
                            std::string value = v.overrides.HasMember(name.c_str())
                                                    ? text(v.overrides, name.c_str())
                                                    : text(entry, "default");
                            if (kind == "color")
                            {
                                colors[name] = value;
                                continue;
                            }
                            std::transform(value.begin(), value.end(), value.begin(),
                                           [](unsigned char c) { return char(std::tolower(c)); });
                            char *stop = nullptr;
                            const double number = std::strtod(value.c_str(), &stop);
                            if (kind == "bool" && (value == "true" || value == "false"))
                                numbers[name] = value == "true";
                            else if ((kind == "int" || kind == "float" || kind == "bool") && stop &&
                                     stop != value.c_str() && *stop == 0)
                                numbers[name] = number;
                            else if (kind == "int" || kind == "float" || kind == "bool")
                                numbers[name] = entry.HasMember("default") && entry["default"].IsNumber()
                                                    ? entry["default"].GetDouble()
                                                : entry.HasMember("default") && entry["default"].IsBool()
                                                    ? double(entry["default"].GetBool())
                                                    : 0.0;
                        }
                        v.liveMotion.SetArray();
                        v.liveMotionErrors.assign(framedLayers.Size(), {});
                        for (unsigned i = 0; i < framedLayers.Size(); ++i)
                        {
                            J motion;
                            try
                            {
                                rui_motion::compileLayer(framedLayers[i], numbers, colors, motion);
                            }
                            catch (const std::exception &problem)
                            {
                                v.liveMotionErrors[i] = problem.what();
                                motion.SetNull();
                            }
                            V copy;
                            copy.CopyFrom(motion, v.liveMotion.GetAllocator());
                            v.liveMotion.PushBack(copy, v.liveMotion.GetAllocator());
                        }
                    }
                }
                // The canvas is framed on its layers. The frame only grows, and rest positions are read when layers
                // are added, removed, shown or hidden, so moving or resizing a layer does not move the view.
                std::string shown = v.path + ' ' + std::to_string(width) + ' ' + std::to_string(height), names;
                for (const auto &layer : framedLayers.GetArray())
                    names += ' ' + str(layer, "name") + (flag(layer, "visible") ? "+" : "-");
                if (shown != v.canvasContentKey)
                {
                    v.canvasContentKey = std::move(shown);
                    v.canvasContent = {};
                    v.canvasLayersKey.clear();
                }
                if (v.dragLayer < 0)
                {
                    const bool atRest = names != v.canvasLayersKey;
                    v.canvasLayersKey = std::move(names);
                    for (unsigned i = 0; i < framedLayers.Size(); ++i)
                    {
                        const auto &layer = framedLayers[i];
                        if (!flag(layer, "visible"))
                            continue;
                        const auto include = [&](ImVec2 low, ImVec2 high) {
                            if (native_rui_preview::ContentBounds::valid(low, high))
                                v.canvasContent.include(low, high);
                        };
                        // A layer at rest is framed whole, also where it leaves the canvas.
                        if (atRest)
                        {
                            const auto &box = layer["bounds"];
                            include({float(box[0].GetDouble()) / width, float(box[1].GetDouble()) / height},
                                    {float(box[2].GetDouble()) / width, float(box[3].GetDouble()) / height});
                        }
                        // Motion counts only on the canvas: layers often wait or leave far outside it.
                        const V *moving = i < v.liveMotion.Size() && v.liveMotion[i].IsObject() ? &v.liveMotion[i] : nullptr;
                        if (moving || layer.HasMember("motion"))
                        {
                            const auto now = rui_motion::sample(layer, timelineTime, duration, moving);
                            const auto anchor = rui_motion::anchor(str(layer, "anchor"));
                            const double nowX = (width - now.width) * anchor.x + now.x,
                                         nowY = (height - now.height) * anchor.y + now.y;
                            if (now.visible)
                                include({std::clamp(float(nowX) / width, 0.f, 1.f), std::clamp(float(nowY) / height, 0.f, 1.f)},
                                        {std::clamp(float(nowX + now.width) / width, 0.f, 1.f),
                                         std::clamp(float(nowY + now.height) / height, 0.f, 1.f)});
                        }
                    }
                }
                const bool framed = !v.canvasWhole && v.canvasContent.any();
                const ImVec2 frameLow = framed ? v.canvasContent.low : ImVec2{0.f, 0.f},
                             frameHigh = framed ? v.canvasContent.high : ImVec2{1.f, 1.f};
                const float margin = rsr::ui::met().space_m; // room for the handles
                const float scale = std::min((avail.x - margin * 2.f) / (width * (frameHigh.x - frameLow.x)),
                                             (avail.y - margin * 2.f) / (height * (frameHigh.y - frameLow.y)));
                if (scale > 0)
                {
                    const auto pane = ImGui::GetCursorScreenPos();
                    v.canvasPane = {pane, {pane.x + avail.x, pane.y + avail.y}};
                    const ImVec2 origin{pane.x + avail.x * .5f - (frameLow.x + frameHigh.x) * .5f * width * scale,
                                        pane.y + avail.y * .5f - (frameLow.y + frameHigh.y) * .5f * height * scale};
                    const ImVec2 end{origin.x + width * scale, origin.y + height * scale};
                    v.canvasOrigin = origin;
                    v.canvasEnd = end;
                    v.canvasScale = scale;
                    const auto &layers = v.preview["preview_layers"];
                    auto liveMotion = [&](unsigned i) -> const V * {
                        return i < v.liveMotion.Size() && v.liveMotion[i].IsObject() ? &v.liveMotion[i] : nullptr;
                    };
                    ImGui::InvisibleButton("RUI canvas", avail);
                    RSR_TUT_TARGET("reinterface.canvas");
                    const ImVec2 mouse = ImGui::GetIO().MousePos;
                    // Where a layer is drawn now, in canvas units. Drawing, picking, dragging and snapping all use it.
                    auto layerBox = [&](unsigned i) {
                        const auto &layer = layers[i];
                        if (liveMotion(i) || layer.HasMember("motion"))
                        {
                            // Animated geometry re-applies the backend anchor rule: (canvas - size) * anchor + offset.
                            const auto now = rui_motion::sample(layer, timelineTime, duration, liveMotion(i));
                            const auto a = rui_motion::anchor(str(layer, "anchor"));
                            const float left = (width - float(now.width)) * a.x + float(now.x),
                                        top = (height - float(now.height)) * a.y + float(now.y);
                            return ImRect{{left, top}, {left + float(now.width), top + float(now.height)}};
                        }
                        const auto &bounds = layer["bounds"];
                        return ImRect{{float(bounds[0].GetDouble()), float(bounds[1].GetDouble())},
                                      {float(bounds[2].GetDouble()), float(bounds[3].GetDouble())}};
                    };
                    auto layerRect = [&](unsigned i, ImVec2 offset = {}) {
                        const auto box = layerBox(i);
                        return ImRect{{origin.x + (box.Min.x + offset.x) * scale, origin.y + (box.Min.y + offset.y) * scale},
                                      {origin.x + (box.Max.x + offset.x) * scale, origin.y + (box.Max.y + offset.y) * scale}};
                    };
                    const ImVec2 handles[] = {{0, 0}, {.5f, 0}, {1, 0}, {1, .5f}, {1, 1}, {.5f, 1}, {0, 1}, {0, .5f}};
                    const ImGuiMouseCursor cursors[] = {ImGuiMouseCursor_ResizeNWSE, ImGuiMouseCursor_ResizeNS,
                                                        ImGuiMouseCursor_ResizeNESW, ImGuiMouseCursor_ResizeEW,
                                                        ImGuiMouseCursor_ResizeNWSE, ImGuiMouseCursor_ResizeNS,
                                                        ImGuiMouseCursor_ResizeNESW, ImGuiMouseCursor_ResizeEW};
                    // Rotated layers: hit-test in each layer's own frame (rotation is about its centre).
                    auto layerAngle = [&](unsigned i) {
                        float degrees =
                            float(rui_motion::sample(layers[i], timelineTime, duration, liveMotion(i)).rotation);
                        if (int(i) == v.dragLayer)
                            degrees += v.dragRotation;
                        return degrees * .0174532925f;
                    };
                    auto toLocal = [](ImVec2 point, ImVec2 centre, float angle) {
                        const float c = std::cos(angle), s = std::sin(angle), x = point.x - centre.x,
                                    y = point.y - centre.y;
                        return ImVec2{centre.x + x * c + y * s, centre.y - x * s + y * c};
                    };
                    auto handleCursor = [&](int handle, float angle) {
                        static constexpr ImGuiMouseCursor byDirection[] = {
                            ImGuiMouseCursor_ResizeEW, ImGuiMouseCursor_ResizeNWSE, ImGuiMouseCursor_ResizeNS,
                            ImGuiMouseCursor_ResizeNESW};
                        const float x = handles[handle].x - .5f, y = handles[handle].y - .5f;
                        float degrees = std::atan2(x * std::sin(angle) + y * std::cos(angle),
                                                   x * std::cos(angle) - y * std::sin(angle)) *
                                        57.2957795f;
                        degrees = std::fmod(degrees + 360.f, 180.f);
                        return byDirection[int(std::lround(degrees / 45.f)) % 4];
                    };
                    // The upright box around a layer as it is turned: what an eye lines up.
                    auto uprightBox = [&](unsigned i) {
                        const auto box = layerBox(i);
                        const float angle = layerAngle(i);
                        if (angle == 0.f)
                            return box;
                        const ImVec2 centre = box.GetCenter();
                        const float c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
                        const ImVec2 half{(box.GetWidth() * c + box.GetHeight() * s) * .5f,
                                          (box.GetWidth() * s + box.GetHeight() * c) * .5f};
                        return ImRect{{centre.x - half.x, centre.y - half.y}, {centre.x + half.x, centre.y + half.y}};
                    };
                    const float knobAway = 20 * s1, handleHalf = 7 * s1;
                    int hotHandle = -1, hotLayer = -1;
                    float hotAngle = 0.f;
                    if (!busy && !v.unchecked && ImGui::IsItemHovered())
                    {
                        if (v.layer >= 0 && v.layer < int(layers.Size()))
                        {
                            const auto rect = layerRect(unsigned(v.layer));
                            hotAngle = layerAngle(unsigned(v.layer));
                            const ImVec2 local = toLocal(mouse, rect.GetCenter(), hotAngle);
                            for (int i = 0; i < 8; ++i)
                            {
                                const ImVec2 at{rect.Min.x + (rect.Max.x - rect.Min.x) * handles[i].x,
                                                rect.Min.y + (rect.Max.y - rect.Min.y) * handles[i].y};
                                if (std::abs(local.x - at.x) <= handleHalf && std::abs(local.y - at.y) <= handleHalf)
                                {
                                    hotHandle = i;
                                    break;
                                }
                            }
                            // The knob above the top edge turns the layer too.
                            if (hotHandle < 0 && std::abs(local.x - rect.GetCenter().x) <= 9 * s1 &&
                                std::abs(local.y - (rect.Min.y - knobAway)) <= 9 * s1)
                            {
                                hotHandle = 8;
                                v.dragPivot = rect.GetCenter();
                            }
                            // Rotation zone: just outside each corner, as in most layout editors.
                            if (hotHandle < 0 && !rect.Contains(local))
                                for (int i = 0; i < 8; i += 2)
                                {
                                    const ImVec2 at{rect.Min.x + (rect.Max.x - rect.Min.x) * handles[i].x,
                                                    rect.Min.y + (rect.Max.y - rect.Min.y) * handles[i].y};
                                    const float sx = handles[i].x == 0 ? -1.f : 1.f,
                                                sy = handles[i].y == 0 ? -1.f : 1.f, dx = local.x - at.x,
                                                dy = local.y - at.y;
                                    if (dx * sx >= -3.f && dy * sy >= -3.f && dx * dx + dy * dy <= 22.f * 22.f)
                                    {
                                        hotHandle = 8;
                                        v.dragPivot = rect.GetCenter();
                                        break;
                                    }
                                }
                        }
                        for (auto index = layers.Size(); index > 0; --index)
                        {
                            const auto r = layerRect(unsigned(index - 1));
                            if (r.Contains(toLocal(mouse, r.GetCenter(), layerAngle(unsigned(index - 1)))))
                            {
                                hotLayer = int(index - 1);
                                break;
                            }
                        }
                        if (hotHandle == 8)
                            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
                        else if (hotHandle >= 0)
                            ImGui::SetMouseCursor(handleCursor(hotHandle, hotAngle));
                        else if (hotLayer >= 0)
                            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
                    }
                    if (!busy && !v.unchecked && hotLayer < 0 && hotHandle < 0 && ImGui::IsItemHovered() &&
                        ImGui::IsMouseClicked(ImGuiMouseButton_Right))
                    {
                        v.canvasMenuAt = mouse;
                        ImGui::OpenPopup("canvas-add");
                    }
                    if (RSR_TUT_DO("reinterface.open_canvas_menu")) v.canvasMenuAt = ImVec2(pane.x + avail.x * .5f, pane.y + avail.y * .5f), ImGui::OpenPopup("canvas-add");
                    RSR_TUT_STATE("reinterface.canvas_menu_open", ImGui::IsPopupOpen("canvas-add"));
                    if (ImGui::BeginPopup("canvas-add"))
                    {
                        RSR_TUT_TARGET_WINDOW("reinterface.canvas_menu");
                        ImGui::TextDisabled("Add");
                        if (ImGui::MenuItem("Shape"))
                        {
                            v.spawnAt = v.canvasMenuAt;
                            addShape();
                        }
                        if (ImGui::MenuItem("Text"))
                        {
                            v.spawnAt = v.canvasMenuAt;
                            addText();
                        }
                        if (ImGui::MenuItem("Image..."))
                        {
                            const auto picked = pick();
                            if (!picked.empty())
                            {
                                v.spawnAt = v.canvasMenuAt;
                                openImageLayer(picked);
                                v.spawnAt.reset();
                            }
                        }
                        ImGui::Separator();
                        if (ImGui::MenuItem("Argument"))
                            addArgument();
                        if (ImGui::MenuItem("Paste", rsr::keys::label("rui.paste").c_str()))
                            v.pasteRequest = true;
                        ImGui::EndPopup();
                    }
                    if (!busy && !v.unchecked && ImGui::IsItemActivated())
                    {
                        v.collapseOnRelease = false;
                        if (hotHandle < 0)
                        {
                            if (ImGui::GetIO().KeyShift && hotLayer >= 0)
                                selectLayer(hotLayer, true);
                            else if (hotLayer >= 0 && v.selection.count(hotLayer) && v.selection.size() > 1)
                            {
                                v.layer = hotLayer;
                                v.argument = -1;
                                v.collapseOnRelease = true;
                            }
                            else
                                selectLayer(hotLayer, false);
                        }
                        v.dragLayer = v.layer;
                        v.dragHandle = hotHandle;
                        v.dragOffset = {};
                        v.dragSize = {};
                        v.dragScale = scale;
                        v.dragRotation = 0.f;
                        v.dragAngle = hotHandle >= 0 && hotHandle < 8 ? hotAngle : 0.f;
                        if (hotHandle == 8)
                            v.dragStartAngle = std::atan2(mouse.y - v.dragPivot.y, mouse.x - v.dragPivot.x);
                    }
                    std::optional<float> snapGuideX, snapGuideY;
                    if (v.dragLayer >= 0)
                    {
                        if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                        {
                            const auto delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Left);
                            const float dx = std::clamp(delta.x / v.dragScale, -1000000.f, 1000000.f),
                                        dy = std::clamp(delta.y / v.dragScale, -1000000.f, 1000000.f);
                            if (v.dragHandle == 8)
                            {
                                const auto now = ImGui::GetMousePos();
                                float degrees =
                                    (std::atan2(now.y - v.dragPivot.y, now.x - v.dragPivot.x) - v.dragStartAngle) *
                                    57.2957795f;
                                degrees = std::remainder(degrees, 360.f);
                                if (ImGui::GetIO().KeyShift)
                                    degrees = std::round(degrees / 15.f) * 15.f;
                                v.dragRotation = degrees;
                            }
                            else if (v.dragHandle < 0)
                                v.dragOffset = {dx, dy};
                            else
                            {
                                const auto rect = layerRect(unsigned(v.dragLayer));
                                const float w = (rect.Max.x - rect.Min.x) / scale,
                                            h = (rect.Max.y - rect.Min.y) / scale;
                                const auto handle = handles[v.dragHandle];
                                // Resize in the layer's own frame, then move its centre so the opposite
                                // edge stays put on screen.
                                const float c = std::cos(v.dragAngle), sn = std::sin(v.dragAngle);
                                const float lx = dx * c + dy * sn, ly = -dx * sn + dy * c;
                                v.dragSize = {
                                    handle.x == .5f ? 0.f
                                                    : std::clamp(handle.x == 0 ? -lx : lx, 1.f - w, 1000000.f - w),
                                    handle.y == .5f ? 0.f
                                                    : std::clamp(handle.y == 0 ? -ly : ly, 1.f - h, 1000000.f - h)};
                                v.dragOffset = {handle.x == 0 ? -v.dragSize.x : 0.f,
                                                handle.y == 0 ? -v.dragSize.y : 0.f};
                                if (v.dragAngle != 0.f)
                                {
                                    const float cx = v.dragOffset.x + v.dragSize.x * .5f,
                                                cy = v.dragOffset.y + v.dragSize.y * .5f;
                                    v.dragOffset = {cx * c - cy * sn - v.dragSize.x * .5f,
                                                    cx * sn + cy * c - v.dragSize.y * .5f};
                                }
                            }
                            if (v.dragHandle != 8 && (v.dragHandle < 0 || v.dragAngle == 0.f) && v.alignmentSnapping &&
                                !ImGui::GetIO().KeyAlt)
                            {
                                const auto base = uprightBox(unsigned(v.dragLayer));
                                std::vector<float> targetsX, targetsY;
                                targetsX.reserve(5 + layers.Size() * 3);
                                targetsY.reserve(5 + layers.Size() * 3);
                                for (int i = 0; i <= 4; ++i)
                                {
                                    targetsX.push_back(width * i * .25f);
                                    targetsY.push_back(height * i * .25f);
                                }
                                for (unsigned i = 0; i < layers.Size(); ++i)
                                    if (int(i) != v.dragLayer && !(v.dragHandle < 0 && v.selection.count(int(i))) &&
                                        flag(layers[i], "visible"))
                                    {
                                        const auto b = uprightBox(i);
                                        targetsX.insert(targetsX.end(), {b.Min.x, b.GetCenter().x, b.Max.x});
                                        targetsY.insert(targetsY.end(), {b.Min.y, b.GetCenter().y, b.Max.y});
                                    }
                                const auto snapAxis = [&](const std::vector<float> &targets, float lo, float hi,
                                                          float &offset, float &size, float edge,
                                                          std::optional<float> &guide) {
                                    float correction = 0, best = 6.f * s1 / scale;
                                    const auto probe = [&](float point) {
                                        for (float target : targets)
                                        {
                                            const float distance = target - point;
                                            if (std::abs(distance) < best)
                                            {
                                                best = std::abs(distance);
                                                correction = distance;
                                                guide = target;
                                            }
                                        }
                                    };
                                    if (v.dragHandle < 0)
                                    {
                                        probe(lo + offset);
                                        probe((lo + hi) * .5f + offset);
                                        probe(hi + offset);
                                        if (guide)
                                            offset += correction;
                                    }
                                    else if (edge != .5f)
                                    {
                                        probe(edge == 0 ? lo + offset : hi + offset + size);
                                        if (guide)
                                        {
                                            const float next = size + (edge == 0 ? -correction : correction);
                                            if (hi - lo + next >= 1.f)
                                            {
                                                size = next;
                                                if (edge == 0)
                                                    offset += correction;
                                            }
                                            else
                                                guide.reset();
                                        }
                                    }
                                };
                                const auto edge = v.dragHandle < 0 ? ImVec2{} : handles[v.dragHandle];
                                snapAxis(targetsX, base.Min.x, base.Max.x, v.dragOffset.x, v.dragSize.x, edge.x,
                                         snapGuideX);
                                snapAxis(targetsY, base.Min.y, base.Max.y, v.dragOffset.y, v.dragSize.y, edge.y,
                                         snapGuideY);
                            }
                        }
                        ImGui::SetMouseCursor(v.dragHandle == 8  ? ImGuiMouseCursor_Hand
                                              : v.dragHandle < 0 ? ImGuiMouseCursor_ResizeAll
                                                                 : handleCursor(v.dragHandle, v.dragAngle));
                        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
                        {
                            // A plain click on a member of a multi-selection (no drag) selects just that layer.
                            if (v.collapseOnRelease && v.dragOffset.x == 0 && v.dragOffset.y == 0)
                                v.selection = {v.layer};
                            v.collapseOnRelease = false;
                            if (v.dragRotation != 0.f)
                            {
                                // Each value grows with its own document's allocator; mixing them leaves
                                // preview members pointing into project memory after the project is reparsed.
                                for (auto [item, allocator] :
                                     {std::pair{&v.project["layers"][v.dragLayer], &v.project.GetAllocator()},
                                      std::pair{&v.preview["preview_layers"][v.dragLayer], &v.preview.GetAllocator()}})
                                {
                                    const double current = item->HasMember("rotation") && (*item)["rotation"].IsNumber()
                                                               ? (*item)["rotation"].GetDouble()
                                                               : 0.;
                                    const double next =
                                        std::round(std::remainder(current + v.dragRotation, 360.) * 100.) / 100.;
                                    if (item->HasMember("rotation"))
                                        (*item)["rotation"].SetDouble(next);
                                    else
                                        item->AddMember("rotation", next, *allocator);
                                }
                                directEdit();
                                v.status = "Rotation updated";
                            }
                            if (v.dragOffset.x != 0 || v.dragOffset.y != 0 || v.dragSize.x != 0 || v.dragSize.y != 0)
                            {
                                const auto targets = v.dragHandle < 0
                                                         ? std::vector<int>(v.selection.begin(), v.selection.end())
                                                         : std::vector<int>{v.dragLayer};
                                for (const int target : targets)
                                {
                                    auto &moved = v.project["layers"][target];
                                    auto &rendered = v.preview["preview_layers"][target];
                                    const auto anchor = str(moved, "anchor");
                                    const double ax = anchor.find("right") != std::string::npos ? 1.
                                                      : anchor == "top" || anchor == "center" || anchor == "bottom"
                                                          ? .5
                                                          : 0.;
                                    const double ay = anchor.find("bottom") != std::string::npos ? 1.
                                                      : anchor == "left" || anchor == "center" || anchor == "right"
                                                          ? .5
                                                          : 0.;
                                    for (auto *item : {&moved, &rendered})
                                    {
                                        (*item)["x"].SetDouble(
                                            std::clamp((*item)["x"].GetDouble() + v.dragOffset.x + ax * v.dragSize.x,
                                                       -1000000., 1000000.));
                                        (*item)["y"].SetDouble(
                                            std::clamp((*item)["y"].GetDouble() + v.dragOffset.y + ay * v.dragSize.y,
                                                       -1000000., 1000000.));
                                        (*item)["width"].SetDouble((*item)["width"].GetDouble() + v.dragSize.x);
                                        (*item)["height"].SetDouble((*item)["height"].GetDouble() + v.dragSize.y);
                                    }
                                    auto &bounds = rendered["bounds"];
                                    bounds[0].SetDouble(bounds[0].GetDouble() + v.dragOffset.x);
                                    bounds[1].SetDouble(bounds[1].GetDouble() + v.dragOffset.y);
                                    bounds[2].SetDouble(bounds[2].GetDouble() + v.dragOffset.x + v.dragSize.x);
                                    bounds[3].SetDouble(bounds[3].GetDouble() + v.dragOffset.y + v.dragSize.y);
                                }
                                directEdit();
                                v.status = "Layout updated";
                            }
                            v.dragLayer = -1;
                            v.dragHandle = -1;
                            v.dragOffset = {};
                            v.dragSize = {};
                            v.dragRotation = 0.f;
                        }
                    }
                    auto draw = ImGui::GetWindowDrawList();
                    draw->PushClipRect(v.canvasPane.Min, v.canvasPane.Max, true);
                    draw->AddRectFilled(origin, end, hex(str(v.preview, "background")));
                    ImRect selectedRect;
                    float selectedAngle = 0.f;
                    std::vector<std::pair<ImRect, float>> otherSelected;
                    bool highlight = false;
                    std::set<fs::path> visibleImages;
                    std::string imageError;
                    for (unsigned index = 0; index < layers.Size(); ++index)
                    {
                        const auto &layer = layers[index];
                        const auto offset = int(index) == v.dragLayer || (v.dragLayer >= 0 && v.dragHandle < 0 &&
                                                                          v.selection.count(int(index)))
                                                ? v.dragOffset
                                                : ImVec2{};
                        auto rect = layerRect(index, offset);
                        if (int(index) == v.dragLayer)
                        {
                            rect.Max.x += v.dragSize.x * scale;
                            rect.Max.y += v.dragSize.y * scale;
                        }
                        const auto motion = rui_motion::sample(layer, timelineTime, duration, liveMotion(index));
                        if (int(index) != v.layer && v.selection.count(int(index)))
                            otherSelected.push_back({rect, float(motion.rotation) * .0174532925f});
                        if (int(index) == v.layer)
                        {
                            selectedRect = rect;
                            highlight = true;
                            selectedAngle =
                                float(motion.rotation + (int(index) == v.dragLayer ? v.dragRotation : 0.f)) *
                                .0174532925f;
                        }
                        ImVec2 lo = rect.Min, hi = rect.Max;
                        if (!flag(layer, "visible") || !motion.visible)
                        {
                            const ImU32 orange = IM_COL32(245, 145, 45, 255);
                            const ImU32 hatch = IM_COL32(245, 145, 45, 125);
                            draw->PushClipRect(lo, hi, true);
                            // Screen-space spacing keeps hidden elements legible at every zoom.
                            const auto clipLo = draw->GetClipRectMin(), clipHi = draw->GetClipRectMax();
                            if (clipHi.x > clipLo.x && clipHi.y > clipLo.y)
                            {
                                const float hatchSpan = clipHi.y - clipLo.y;
                                for (float x = clipLo.x - hatchSpan; x < clipHi.x; x += 12.f)
                                    draw->AddLine({x, clipHi.y}, {x + hatchSpan, clipLo.y}, hatch, 1.f);
                            }
                            draw->PopClipRect();
                            draw->AddRect(lo, hi, orange, 0.f, 0, 2.f);
                            continue;
                        }
                        auto color = hex(motion.color);
                        auto kind = str(layer, "kind");
                        const int firstVertex = draw->VtxBuffer.Size;
                        if (kind == "rectangle")
                            draw->AddRectFilled(lo, hi, color);
                        else if (kind == "ellipse")
                            draw->AddEllipseFilled({(lo.x + hi.x) * .5f, (lo.y + hi.y) * .5f},
                                                   {(hi.x - lo.x) * .5f, (hi.y - lo.y) * .5f}, color);
                        else if (kind == "image")
                        {
                            try
                            {
                                const auto file = imagePath(str(layer, "image_path"));
                                visibleImages.insert(file);
                                const auto &image = imageLayer(path_text(file, false));
                                if (!image.error.empty())
                                    throw Error(image.error);
                                draw->AddImage((ImTextureID)(intptr_t)image.texture.GetSRV(), lo, hi, {0, 0}, {1, 1},
                                               color);
                            }
                            catch (const std::exception &error)
                            {
                                if (imageError.empty())
                                    imageError = str(layer, "name") + ": " + error.what();
                                draw->AddRectFilled(lo, hi, IM_COL32(49, 40, 50, 255));
                                draw->AddRect(lo, hi, IM_COL32(210, 115, 135, 255));
                            }
                        }
                        else
                        {
                            draw->AddRect(rect.Min, rect.Max, IM_COL32(235, 75, 75, 255), 0.f, 0, 1.f);
                            auto rendered =
                                layer.HasMember("rendered_text") ? str(layer, "rendered_text") : str(layer, "text");
                            if (rendered.empty())
                                rendered = "SAMPLE TEXT";
                            auto fontSize = float(motion.fontSize) * scale;
                            auto wrap = std::max(1.f, hi.x - lo.x);
                            auto size = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, wrap, rendered.c_str());
                            if (str(layer, "align") == "center")
                                lo.x += (wrap - size.x) * .5f;
                            else if (str(layer, "align") == "right")
                                lo.x += wrap - size.x;
                            // Canvas-only contrast edge; exported text retains its authored color.
                            const float light =
                                (color & 255) * .2126f + ((color >> 8) & 255) * .7152f + ((color >> 16) & 255) * .0722f;
                            const ImU32 edge = light > 128 ? IM_COL32(0, 0, 0, 190) : IM_COL32(255, 255, 255, 190);
                            for (const ImVec2 shift : {ImVec2{-1, 0}, ImVec2{1, 0}, ImVec2{0, -1}, ImVec2{0, 1}})
                                draw->AddText(ImGui::GetFont(), fontSize, {lo.x + shift.x, lo.y + shift.y}, edge,
                                              rendered.c_str(), nullptr, wrap);
                            draw->AddText(ImGui::GetFont(), fontSize, lo, color, rendered.c_str(), nullptr, wrap);
                            if (int(index) == v.layer && std::fmod(ImGui::GetTime(), 1.0) < .55)
                            {
                                const auto lastLine = rendered.find_last_of('\n');
                                const char *tail =
                                    rendered.c_str() + (lastLine == std::string::npos ? 0 : lastLine + 1);
                                const auto lastSize = ImGui::GetFont()->CalcTextSizeA(fontSize, FLT_MAX, wrap, tail);
                                const ImVec2 caret{std::min(hi.x - 1.f, lo.x + lastSize.x + 2.f),
                                                   lo.y + std::max(0.f, size.y - fontSize)};
                                draw->AddLine(caret, {caret.x, caret.y + fontSize}, IM_COL32(255, 185, 80, 255), 2.f);
                            }
                        }
                        rui_motion::transform(draw, firstVertex, rect.GetCenter(),
                                              motion.rotation + (int(index) == v.dragLayer ? v.dragRotation : 0.f),
                                              motion.opacity);
                    }
                    // The canvas edge: what lies outside stays visible but dimmed.
                    {
                        const ImRect &view = v.canvasPane;
                        const ImVec2 lo{std::clamp(origin.x, view.Min.x, view.Max.x), std::clamp(origin.y, view.Min.y, view.Max.y)},
                            hi{std::clamp(end.x, view.Min.x, view.Max.x), std::clamp(end.y, view.Min.y, view.Max.y)};
                        const ImU32 shade = rsr::ui::with_alpha(rui_look::kDeep, .72f);
                        draw->AddRectFilled(view.Min, {view.Max.x, lo.y}, shade);
                        draw->AddRectFilled({view.Min.x, hi.y}, view.Max, shade);
                        draw->AddRectFilled({view.Min.x, lo.y}, {lo.x, hi.y}, shade);
                        draw->AddRectFilled({hi.x, lo.y}, {view.Max.x, hi.y}, shade);
                        draw->AddRect({origin.x - s1, origin.y - s1}, {end.x + s1, end.y + s1}, rui_look::kFieldLine, 0.f, 0,
                                      std::max(1.f, s1));
                    }
                    for (const auto &[box, angle] : otherSelected)
                    {
                        const ImVec2 c = box.GetCenter();
                        const float ca = std::cos(angle), sa = std::sin(angle);
                        auto turn = [&](float x, float y) {
                            x -= c.x;
                            y -= c.y;
                            return ImVec2{c.x + x * ca - y * sa, c.y + x * sa + y * ca};
                        };
                        draw->AddQuad(turn(box.Min.x, box.Min.y), turn(box.Max.x, box.Min.y),
                                      turn(box.Max.x, box.Max.y), turn(box.Min.x, box.Max.y),
                                      ImGui::GetColorU32(ImGuiCol_HeaderActive, .8f), 1.5f);
                    }
                    if (highlight)
                    {
                        const auto color = flag(layers[v.layer], "visible") ? rui_look::kCyan : IM_COL32(245, 145, 45, 255);
                        const ImVec2 centre = selectedRect.GetCenter();
                        const float ca = std::cos(selectedAngle), sa = std::sin(selectedAngle);
                        auto turn = [&](ImVec2 point) {
                            const float x = point.x - centre.x, y = point.y - centre.y;
                            return ImVec2{centre.x + x * ca - y * sa, centre.y + x * sa + y * ca};
                        };
                        auto handlePoint = [&](ImVec2 handle) {
                            return turn({selectedRect.Min.x + (selectedRect.Max.x - selectedRect.Min.x) * handle.x,
                                         selectedRect.Min.y + (selectedRect.Max.y - selectedRect.Min.y) * handle.y});
                        };
                        draw->AddQuad(handlePoint({0, 0}), handlePoint({1, 0}), handlePoint({1, 1}),
                                      handlePoint({0, 1}), rui_look::kWhite, 2.f);
                        const float half = (selectedRect.Max.y - selectedRect.Min.y) * .5f;
                        const ImVec2 edge = turn({centre.x, centre.y - half}), knob = turn({centre.x, centre.y - half - knobAway});
                        draw->AddLine(edge, knob, rui_look::kWhite, 2.f);
                        draw->AddCircleFilled(knob, 7 * s1, rui_look::kWhite);
                        draw->AddCircleFilled(knob, 5 * s1, color);
                        for (int corner = 0; corner < 8; corner += 2)
                        {
                            const auto handle = handles[corner];
                            const ImVec2 at = handlePoint(handle);
                            const float sx = handle.x == 0 ? -1.f : 1.f, sy = handle.y == 0 ? -1.f : 1.f;
                            const float base = std::atan2(sy, sx) + selectedAngle;
                            draw->PathArcTo(at, 13.f, base - .75f, base + .75f, 10);
                            draw->PathStroke(IM_COL32(255, 185, 80, 200), 0, 2.f);
                        }
                        for (const auto handle : handles)
                        {
                            const ImVec2 at = handlePoint(handle);
                            const float inner = handleHalf - 2 * s1;
                            draw->AddRectFilled({at.x - handleHalf, at.y - handleHalf},
                                                {at.x + handleHalf, at.y + handleHalf}, rui_look::kWhite);
                            draw->AddRectFilled({at.x - inner, at.y - inner}, {at.x + inner, at.y + inner}, color);
                        }
                    }
                    if (snapGuideX || snapGuideY)
                    {
                        const ImU32 gridColor = IM_COL32(75, 170, 245, 65), guideColor = IM_COL32(75, 190, 255, 255);
                        const auto dashed = [&](ImVec2 a, ImVec2 b, ImU32 color) {
                            const float step = 10 * s1, dash = 5 * s1, weight = std::max(1.f, s1);
                            const bool upright = a.x == b.x;
                            const float last = upright ? b.y : b.x;
                            for (float at = upright ? a.y : a.x; at < last; at += step)
                            {
                                const float stop = std::min(at + dash, last);
                                draw->AddLine(upright ? ImVec2{a.x, at} : ImVec2{at, a.y},
                                              upright ? ImVec2{a.x, stop} : ImVec2{stop, a.y}, color, weight);
                            }
                        };
                        for (int i = 1; i < 4; ++i)
                        {
                            const float x = origin.x + width * scale * i * .25f,
                                        y = origin.y + height * scale * i * .25f;
                            dashed({x, origin.y}, {x, end.y}, gridColor);
                            dashed({origin.x, y}, {end.x, y}, gridColor);
                        }
                        if (snapGuideX)
                        {
                            const float x = origin.x + *snapGuideX * scale;
                            dashed({x, v.canvasPane.Min.y}, {x, v.canvasPane.Max.y}, guideColor);
                        }
                        if (snapGuideY)
                        {
                            const float y = origin.y + *snapGuideY * scale;
                            dashed({v.canvasPane.Min.x, y}, {v.canvasPane.Max.x, y}, guideColor);
                        }
                    }
                    draw->PopClipRect();
                    // Keep visible images and the one the properties panel is editing (resolved like the cache keys).
                    std::optional<fs::path> editedImage;
                    if (v.modal == "Layer properties")
                        if (const auto field = v.fields.find("image_path");
                            field != v.fields.end() && !field->second.empty())
                            editedImage = imagePath(field->second);
                    std::erase_if(v.images, [&](const auto &entry) {
                        return !visibleImages.contains(entry.first) && !thumbImages.contains(entry.first) &&
                               (!editedImage || entry.first != *editedImage);
                    });
                    if (!imageError.empty())
                    {
                        const auto label = ImVec2{std::max(origin.x, v.canvasPane.Min.x) + 12.f,
                                                  std::max(origin.y, v.canvasPane.Min.y + 60 * s1) + 12.f};
                        draw->AddText(ImGui::GetFont(), ImGui::GetFontSize(), label, IM_COL32(255, 170, 183, 255),
                                      imageError.c_str(), nullptr, std::max(1.f, std::min(end.x, v.canvasPane.Max.x) - label.x - 12.f));
                    }
                    if (rui_look::ToolPlate tools("canvas-tools", v.canvasPane.Min, v.canvasPane.Max); tools)
                    {
                        ImGui::BeginDisabled(busy);
                        if (tools.button("add", rsr::ui::Icon::Plus, "Add"))
                            ImGui::OpenPopup("add-layer");
                        ImGui::EndDisabled();
                        tip("Add a shape, text or image layer.");
                        addMenu();
                        if (tools.button("fit", rsr::ui::Icon::Layers, "Fit layers", !v.canvasWhole))
                        {
                            v.canvasWhole = false;
                            v.canvasContentKey.clear();
                        }
                        RSR_TUT_CONTROL("reinterface.fit_layers");
                        tip("Fill the preview with the visible layers.");
                        if (tools.button("whole", rsr::ui::Icon::Maximize, "Whole canvas", v.canvasWhole))
                            v.canvasWhole = true;
                        RSR_TUT_CONTROL("reinterface.whole_canvas");
                        tip(("Show the full canvas, " + text(v.preview, "width") + " x " + text(v.preview, "height") + ".").c_str());
                        if (tools.button("snap", rsr::ui::Icon::Magnet, "Snap", v.alignmentSnapping))
                            v.alignmentSnapping = !v.alignmentSnapping;
                        (void)RSR_TUT_BOOL("reinterface.snap", &v.alignmentSnapping);
                        tip("Snap edges and centers to canvas quarters and other layers. Hold Alt while dragging to bypass.");
                    }
                    ImGui::SetCursorScreenPos({pane.x, pane.y + avail.y + ImGui::GetStyle().ItemSpacing.y});
                    const auto bench = native_rui_preview::playback_timeline(play, marks, false);
                    RSR_TUT_TARGET_RECT("reinterface.timeline", bench.low, ImVec2(pane.x + avail.x, ImGui::GetItemRectMax().y));
                    RSR_TUT_TARGET_RECT("reinterface.playback", bench.low, bench.high);
                    if (bench.loop)
                    {
                        // Loop writes the project setting (default on) and the live preview together.
                        for (auto *target : {&v.project, &v.preview})
                        {
                            if (target->HasMember("loop"))
                                (*target)["loop"].SetBool(v.playback.loop);
                            else
                                target->AddMember("loop", v.playback.loop, target->GetAllocator());
                        }
                        directEdit();
                    }
                }
            }
            else
                ImGui::TextWrapped("Add a layer to begin");
            ImGui::EndChild();
            ImGui::SameLine(0, paneGap);
            rui_look::ground({0, 0}, false);
            look.emplace(false);
            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {24 * s1, 14 * s1});
            ImGui::BeginChild("properties", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
            ImGui::PopStyleVar();
            RSR_TUT_TARGET_WINDOW("reinterface.properties");
            propertiesPanel();
            RSR_TUT_STATE("reinterface.links_open", tutorialLinksOpen);
            RSR_TUT_STATE("reinterface.advanced_open", tutorialAdvancedOpen);
            ImGui::EndChild();
            look.reset();
            ImGui::EndChild();
        }
        {
            // Operations requested from menus or toolbars open their parameter dialog in any mode.
            if (!busy && s.focusFrames == 0 && !preparedOperation.empty())
            {
                v.inspectorAction = std::move(preparedOperation);
                preparedOperation.clear();
                v.modal = v.inspectorAction == "bundle"                     ? "Build for the game"
                          : v.inspectorAction == "export-callback-template" ? "C++ code template"
                          : v.inspectorAction == "export-script"            ? "Placement script"
                                                                            : "Build the package only";
                s.tool = NativeRuiPage;
                const auto &actions = s.catalog["tools"][s.tool]["actions"];
                for (unsigned i = 0; i < actions.Size(); ++i)
                {
                    if (str(actions[i], "id") == v.inspectorAction)
                    {
                        s.action = i;
                        openNativeOperation = true;
                        break;
                    }
                }
            }
        }
        const bool showNativeComponents = !start && v.mode == 2;
        if (showNativeComponents)
        {
            if (v.selectTab == 2)
                v.selectTab = -1;
            ImGui::BeginDisabled(busy);
            if (request("open-control"))
            {
                auto path = pick();
                if (!path.empty())
                    openProject(path);
            }
            widgetCatalog();
            if (request("bundle"))
            {
                s.values["rui/bundle/path"] = is_native_rui_project(v.nativeProject) ? v.nativePath : "";
                s.values["rui/bundle/image"].clear();
                s.values["rui/bundle/anchor_job"] = "-1";
                s.values["rui/native/@prepared-operation"] = "bundle";
            }
            if (v.nativeBundle.IsObject())
            {
                if (request("squirrel") || std::exchange(v.openSquirrel, false))
                    ImGui::OpenPopup("Test in game");
                if (ImGui::BeginPopupModal("Test in game", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
                {
                    RSR_TUT_TARGET_WINDOW("nativerui.squirrel");
                    const auto &api = v.nativeBundle["squirrel"];
                    const auto bundle = str(v.nativeBundle, "output");
                    ImGui::TextWrapped("Click a command to copy it, then paste it into the game console");
                    rsr::ui::help_tooltip(
                        "Set: layer number, X, Y, width, height (0 to 1), rotation in degrees, opacity (0 to 1)");
                    if (!bundle.empty() && rui_aligned_button("Open the folder"))
                        ShellExecuteW(nullptr, L"open", path_utf8(bundle).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                    if (!bundle.empty()) RSR_TUT_TARGET("nativerui.squirrel.folder");
                    if (api.HasMember("commands") && api["commands"].IsObject())
                    {
                        std::string all;
                        const auto &commands = api["commands"];
                        for (auto item = commands.MemberBegin(); item != commands.MemberEnd(); ++item)
                        {
                            const auto &action = *item;
                            if (!action.value.IsString())
                                continue;
                            ImGui::PushID(action.name.GetString());
                            if (rui_aligned_button(action.name.GetString(), {160, 0}))
                                ImGui::SetClipboardText(action.value.GetString());
                            ImGui::SameLine();
                            ImGui::TextUnformatted(action.value.GetString());
                            all += std::string(action.value.GetString()) + "\n";
                            ImGui::PopID();
                        }
                        if (rui_aligned_button("Copy commands"))
                            ImGui::SetClipboardText(all.c_str());
                        ImGui::SameLine();
                    }
                    if (api.HasMember("arguments") && api["arguments"].IsObject() && !api["arguments"].ObjectEmpty())
                    {
                        // Preview values drive the native image editor's binding preview behind this dialog.
                        auto &editor = v.nativeImages;
                        const std::string prefix =
                            api.HasMember("prefix") && api["prefix"].IsString() ? api["prefix"].GetString() : "";
                        ImGui::SeparatorText("Try values");
                        bool changed = false;
                        for (auto item = api["arguments"].MemberBegin(); item != api["arguments"].MemberEnd(); ++item)
                        {
                            const std::string name = item->name.GetString();
                            const double fallback = item->value.IsNumber() ? item->value.GetDouble() : 0.0;
                            auto [entry, added] = editor.argumentOverrides.try_emplace(name, fallback);
                            float value = float(entry->second);
                            ImGui::PushID(name.c_str());
                            ImGui::SetNextItemWidth(220);
                            if (ImGui::DragFloat(name.c_str(), &value, .05f, 0.f, 0.f, "%.3f"))
                            {
                                entry->second = value;
                                changed = true;
                            }
                            char number[32];
                            std::snprintf(number, sizeof number, "%g", entry->second);
                            const std::string command =
                                "script_client " + prefix + "_SetArg(\"" + name + "\", " + number + ")";
                            ImGui::SameLine();
                            if (rui_aligned_button("Copy"))
                                ImGui::SetClipboardText(command.c_str());
                            ImGui::SameLine();
                            ImGui::TextDisabled("%s", command.c_str());
                            ImGui::PopID();
                        }
                        if (changed)
                            editor.preview = true;
                        if (rui_aligned_button(editor.playing ? "Pause preview" : "Play preview"))
                        {
                            editor.playing = !editor.playing;
                            editor.preview = true;
                            editor.wrapPreview = true;
                        }
                        ImGui::SameLine();
                        if (rui_aligned_button("Reset to defaults"))
                            editor.argumentOverrides.clear();
                        if (editor.layers.empty())
                            ImGui::TextDisabled("Open Image layers to see the change");
                    }
                    if (rui_aligned_button("Close"))
                        ImGui::CloseCurrentPopup();
                    ImGui::EndPopup();
                }
            }
            if (is_native_rui_project(v.nativeProject))
            {
                if (v.nativeAutomatic || v.nativeProject.HasMember("image_defaults") || v.nativeFieldsDirty ||
                    v.nativeImages.dirty || !v.nativeImages.layers.empty())
                {
                    if (request("save") && saveNative() && showOwnPictures(v.nativeSaved))
                        reloadNative(true);
                }
                if (request("recompile"))
                {
                    s.values["rui/recompile/path"] = v.nativePath;
                    s.values["rui/native/@prepared-operation"] = "recompile";
                }
                if (request("placement"))
                {
                    s.values["rui/export-script/path"] = v.nativePath;
                    s.values["rui/native/@prepared-operation"] = "export-script";
                }
                if (request("callback"))
                    s.values["rui/native/@prepared-operation"] = "export-callback-template";
                if (request("render"))
                {
                    v.nativeJobSelection = v.nativePreview.selectedJob;
                    reloadNative();
                    v.nativeSelectPreview = true;
                }
                if (request("add-layer"))
                {
                    auto image = pick();
                    if (!image.empty())
                    {
                        const auto width = v.nativePreview.width, height = v.nativePreview.height;
                        const float aspect = width > 0.f && height > 0.f ? width / height : 16.f / 9.f;
                        v.nativeImages.add(image, device, aspect);
                        v.nativeImages.selectTab = true;
                    }
                }
                struct ImageInput
                {
                    unsigned offset;
                    std::string name;
                };
                std::vector<ImageInput> imageInputs;
                if (v.nativeProject.HasMember("argument_descriptors") &&
                    v.nativeProject["argument_descriptors"].IsArray())
                {
                    for (const auto &input : v.nativeProject["argument_descriptors"].GetArray())
                    {
                        if (input.IsObject() && input.HasMember("kind") && input["kind"].IsInt() &&
                            input["kind"].GetInt() == 12 && input.HasMember("offset") && input["offset"].IsUint())
                            imageInputs.push_back({input["offset"].GetUint(), str(input, "name")});
                    }
                }
                v.nativeHasImageInputs = !imageInputs.empty();
                if (!imageInputs.empty())
                {
                    if (request("add-input"))
                    {
                        v.imageOffset = imageInputs.front().offset;
                        const auto input = v.nativeInputs.arguments.find(v.imageOffset);
                        v.nativeImagePath = input != v.nativeInputs.arguments.end() &&
                                                    std::holds_alternative<std::string>(input->second)
                                                ? std::get<std::string>(input->second)
                                                : std::string{};
                        v.nativeImageError.clear();
                        openNativeImage = true;
                    }
                }
                if (openNativeImage)
                    ImGui::OpenPopup("Picture of an image input");
                ruiBindingOpen = ImGui::IsPopupOpen("Picture of an image input");
                RSR_TUT_STATE("nativerui.binding_open", ruiBindingOpen);
                if (ImGui::BeginPopupModal("Picture of an image input", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
                {
                    RSR_TUT_TARGET_WINDOW("nativerui.binding");
                    const auto inputName = [&](unsigned at) {
                        const auto row = std::find_if(imageInputs.begin(), imageInputs.end(),
                                                      [&](const auto &input) { return input.offset == at; });
                        return row == imageInputs.end() ? std::string("Choose an input")
                               : row->name.empty() ? "Picture " + std::to_string(row - imageInputs.begin() + 1)
                                                   : row->name;
                    };
                    const auto selection = inputName(v.imageOffset);
                    ImGui::SetNextItemWidth(400);
                    if (ImGui::BeginCombo("Image input", selection.c_str()))
                    {
                        for (const auto &[offset, name] : imageInputs)
                        {
                            ImGui::PushID(int(offset));
                            const bool picked = ImGui::Selectable(inputName(offset).c_str(), offset == v.imageOffset);
                            ImGui::PopID();
                            if (picked)
                            {
                                v.imageOffset = offset;
                                const auto input = v.nativeInputs.arguments.find(offset);
                                v.nativeImagePath = input != v.nativeInputs.arguments.end() &&
                                                            std::holds_alternative<std::string>(input->second)
                                                        ? std::get<std::string>(input->second)
                                                        : std::string{};
                            }
                        }
                        ImGui::EndCombo();
                    }
                    RSR_TUT_TARGET("nativerui.binding.input");
                    ImGui::SetNextItemWidth(400);
                    ImGui::InputText("Picture name in the game", &v.nativeImagePath);
                    (void)RSR_TUT_STRING("nativerui.binding.path", &v.nativeImagePath);
                    if (rui_aligned_button("Use my own picture..."))
                    {
                        try
                        {
                            const auto file = path_utf8(pick());
                            if (!file.empty())
                            {
                                // The file can change or go before the project is saved, so RUT keeps a copy.
                                const auto name = rui_own_picture(file).name;
                                const auto kept = session / path_utf8(rui_own_picture_package(name)).concat(file.extension().native());
                                fs::create_directories(session);
                                fs::copy_file(file, kept, fs::copy_options::overwrite_existing);
                                v.ownPictures.insert_or_assign(name, kept);
                                v.nativeImagePath = name;
                                v.nativeImageError.clear();
                            }
                        }
                        catch (const std::exception &cause)
                        {
                            v.nativeImageError = cause.what();
                        }
                    }
                    RSR_TUT_TARGET("nativerui.binding.export");
                    if (!v.nativeImageError.empty())
                        ImGui::TextWrapped("%s", v.nativeImageError.c_str());
                    ImGui::BeginDisabled(v.nativeImagePath.empty() || v.nativePreviewLoad.valid());
                    if (rui_primary_button("Apply image"))
                    {
                        auto &allocator = v.nativeProject.GetAllocator();
                        if (!v.nativeProject.HasMember("image_defaults"))
                            v.nativeProject.AddMember("image_defaults", V(rapidjson::kObjectType), allocator);
                        const auto key = std::to_string(v.imageOffset);
                        setText(v.nativeProject["image_defaults"], key.c_str(), v.nativeImagePath, allocator);
                        const auto own = v.ownPictures.find(v.nativeImagePath);
                        if (own != v.ownPictures.end())
                            setText(rui_object(v.nativeProject, "own_pictures", allocator), own->first.c_str(),
                                    path_text(own->second, false), allocator);
                        v.nativeFieldsDirty = true;
                        changeNative({RuiPreviewAction::Kind::Argument, v.imageOffset, v.nativeImagePath});
                        v.status = own == v.ownPictures.end()
                                       ? "Picture set. Build the RUI to use it in the game."
                                       : "Picture set. Saving or building the RUI packs it for the game.";
                        ImGui::CloseCurrentPopup();
                    }
                    RSR_TUT_CONTROL("nativerui.binding.apply");
                    ImGui::EndDisabled();
                    ImGui::SameLine();
                    if (rui_aligned_button("Cancel"))
                        ImGui::CloseCurrentPopup();
                    RSR_TUT_CONTROL("nativerui.binding.cancel");
                    ImGui::EndPopup();
                }
            }
            ImGui::EndDisabled();
            ImGui::BeginChild("native-components-scroll", {0, -40});
            if (v.nativeView == 1)
                v.stage.draw(device, s.python, v.nativeProject, v.nativeFieldsDirty, v.nativePath, s.ruiPackages,
                             v.nativeInputs);
            else if (v.nativeDecompileLoad.valid() || (v.awaiting && v.nativeJob && v.inspectorAction == "decompile"))
            {
                ImGui::TextDisabled("Opening the requested widget...");
            }
            else if (is_native_rui_project(v.nativeProject))
                draw_rui_native_components(
                    v.nativeProject, v.nativePath, v.nativePreview, changeNative, v.nativeImages.selectTab,
                    [&](float width, float height) {
                        if (rui_aligned_button("Add image layer..."))
                            v.nativeRequest = "add-layer";
                        RSR_TUT_TARGET("nativerui.image.add");
                        tip("Add a PNG picture. Drag its corner on the preview to resize it.");
                        if (v.nativeHasImageInputs)
                        {
                            ImGui::SameLine();
                            if (rui_aligned_button("Set an image input..."))
                                v.nativeRequest = "add-input";
                            RSR_TUT_TARGET("nativerui.image.bind");
                            tip("Give a picture to a place that the game fills.");
                        }
                        v.nativeImages.controls(width, height, device);
                    },
                    [&](ImDrawList &painter, ImVec2 origin, ImVec2 end, bool hovered) {
                        v.nativeImages.paint(painter, origin, end, hovered, device);
                    },
                    v.nativeFieldsDirty, v.nativeSelectPreview,
                    [&]() {
                        ImGui::BeginDisabled(busy || v.nativePreviewLoad.valid());
                        if (rui_aligned_button("Refresh preview"))
                            v.nativeRequest = "render";
                        RSR_TUT_TARGET("nativerui.render_draft");
                        ImGui::EndDisabled();
                        tip("Render the preview again from the unsaved edits.");
                    });
            else
                ImGui::TextDisabled("Open a game RUI from the File menu");
            ImGui::EndChild();
        }
    }
    if (openNativeOperation)
    {
        ImGui::OpenPopup("###rui-operation");
        ImGui::SetNextWindowFocus();
    }
    ImGui::SetNextWindowSize({700, 0}, ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints({420, 180}, {1000, 760});
    RSR_TUT_STATE("nativerui.operation_open", ImGui::IsPopupOpen("###rui-operation"));
    if (ImGui::BeginPopupModal((v.modal + "###rui-operation").c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        RSR_TUT_TARGET_WINDOW("nativerui.operation_window");
        auto &action = s.catalog["tools"][s.tool]["actions"][s.action];
        ImGui::BeginChild("Operation parameters", {0, std::min(480.f, ImGui::GetMainViewport()->WorkSize.y * .55f)},
                          ImGuiChildFlags_ResizeY);
        const bool positionedLayers =
            v.inspectorAction == "bundle" && s.values["rui/bundle/path"] == v.nativePath &&
            (v.nativeImages.dirty || v.nativeProject.HasMember("image_layers") || !v.nativeImages.layers.empty());
        if (positionedLayers)
            ImGui::Text("%zu added pictures", v.nativeImages.layers.size());
        const auto listed = [&](const V &field) {
            const auto key = str(field, "key");
            // Suppressed options are filled in by the worker; it also uses every core by itself.
            return !(str(field, "help") == "==SUPPRESS==" || key == "workers" || key == "rsx_text" ||
                     key == "image_defaults_json" || key == "image_layer_draft" ||
                     (positionedLayers &&
                      (key == "image" || key == "anchor_job" || key == "image_canvas" || key == "opacity")));
        };
        const auto draw = [&](V &field) {
            const auto key = str(field, "key");
            rui_name_field(field, v.inspectorAction, s.catalog.GetAllocator());
            const ImVec2 fieldTop = ImGui::GetCursorScreenPos();
            command_field(s, field);
            RSR_TUT_TARGET_RECT_N("nativerui.operation.field.", key, fieldTop, ImVec2(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetCursorScreenPos().y));
        };
        bool rare = false;
        for (auto &field : action["fields"].GetArray())
            if (listed(field))
            {
                if (rui_rare_field(str(field, "key")))
                    rare = true;
                else
                    draw(field);
            }
        if (rare && ImGui::CollapsingHeader("Advanced"))
            for (auto &field : action["fields"].GetArray())
                if (listed(field) && rui_rare_field(str(field, "key")))
                    draw(field);
        ImGui::EndChild();
        if (rui_primary_button("Start"))
        {
            try
            {
                {
                    const bool writesOutput = v.inspectorAction != "inspect" &&
                                              v.inspectorAction != "jobs" && v.inspectorAction != "validate-batch";
                    auto args = arguments(s);
                    if (positionedLayers && s.values["rui/bundle/path"] == v.nativePath)
                    {
                        const auto draft = session / "image-layers.json";
                        write(draft, json(v.nativeImages.draft()));
                        args.insert(args.end(), {"--image-layer-draft", path_text(draft, false)});
                    }
                    if ((v.inspectorAction == "recompile" || v.inspectorAction == "bundle") &&
                        is_native_rui_project(v.nativeProject) &&
                        s.values["rui/" + v.inspectorAction + "/path"] == v.nativePath &&
                        v.nativeProject.HasMember("image_defaults"))
                    {
                        args.insert(args.end(), {"--image-defaults-json", json(v.nativeProject["image_defaults"])});
                    }
                    if (v.nativeFieldsDirty &&
                        (v.inspectorAction == "recompile" || v.inspectorAction == "bundle" ||
                         v.inspectorAction == "export-script") &&
                        s.values["rui/" + v.inspectorAction + "/path"] == v.nativePath)
                    {
                        auto source = std::find(args.begin(), args.end(), v.nativePath);
                        if (source == args.end())
                            throw Error("Choose the open RUI project as the source.");
                        const auto draft =
                            save_rui_decompile(v.nativeProject, v.nativePath, rui_decompile_folder(), v.nativeImages);
                        *source = path_text(draft / "control.json", false);
                    }
                    if (v.inspectorAction == "bundle")
                        v.nativeBundle.SetNull();
                    submitNative(std::move(args), writesOutput);
                }
                ImGui::CloseCurrentPopup();
            }
            catch (const std::exception &error)
            {
                v.status = error.what();
            }
        }
        RSR_TUT_TARGET("nativerui.operation.run");
        ImGui::SameLine();
        if (rui_aligned_button("Cancel"))
            ImGui::CloseCurrentPopup();
        RSR_TUT_CONTROL("nativerui.operation.cancel");
        ImGui::EndPopup();
    }
    const auto leaveWidget = [&] {
        const auto path = std::exchange(v.pendingPath, {});
        if (std::exchange(v.discardAction, 0) == 1)
            newProject();
        else
            openProject(path, true);
    };
    if (v.savedThen && !v.saveRequest && !v.saving && !busy)
    {
        v.savedThen = false;
        if (v.closeSaved)
            leaveWidget();
        else // not saved, or edited meanwhile: the widget stays open
        {
            v.pendingPath.clear();
            v.discardAction = 0;
        }
    }
    if (std::exchange(v.askDiscard, false) || openDiscardDialog)
        ImGui::OpenPopup("Unsaved project");
    if (ImGui::BeginPopupModal("Unsaved project", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        RSR_TUT_TARGET_WINDOW("reinterface.unsaved_window");
        ImGui::TextUnformatted("The widget has unsaved changes. Save them first?");
        if (rui_primary_button("Save"))
        {
            v.saveRequest = v.savedThen = true;
            v.closeSaved = false;
            ImGui::CloseCurrentPopup();
        }
        RSR_TUT_TARGET("reinterface.unsaved.save");
        ImGui::SameLine();
        if (rui_aligned_button("Discard"))
        {
            leaveWidget();
            ImGui::CloseCurrentPopup();
        }
        RSR_TUT_TARGET("reinterface.unsaved.discard");
        ImGui::SameLine();
        if (rui_aligned_button("Keep editing"))
        {
            v.pendingPath.clear();
            v.discardAction = 0;
            ImGui::CloseCurrentPopup();
        }
        RSR_TUT_CONTROL("reinterface.unsaved.keep");
        ImGui::EndPopup();
    }
    if (ImGui::BeginPopupModal("RUI properties", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
    {
        propertiesEditor(false);
        ImGui::SameLine();
        if (rui_aligned_button("Cancel"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    s.ruiViewPending = v.awaiting != 0 || v.selectTab == 2 || openNativeOperation || v.imageExport.valid() ||
                       v.nativePreviewLoad.valid() || v.nativeDecompileLoad.valid() ||
                       !v.nativePreview.pendingDirectories.empty() || v.captureWidget ||
                       !captureOpen.empty() || (start && v.startPictures.loading());
    if (std::exchange(v.openReport, false))
        ImGui::OpenPopup("Tool report");
    RSR_TUT_STATE("reinterface.report_open", ImGui::IsPopupOpen("Tool report"));
    ImGui::SetNextWindowSize({760.f, 480.f}, ImGuiCond_Appearing);
    if (ImGui::BeginPopupModal("Tool report"))
    {
        RSR_TUT_TARGET_WINDOW("reinterface.report");
        native_rui_preview::draw_dependency_warnings(v.nativePreview);
        ImGui::BeginChild("tool-report-text", {0, -ImGui::GetFrameHeightWithSpacing()}, ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_HorizontalScrollbar);
        ImGui::TextUnformatted(v.inspector.empty() ? "No report yet." : v.inspector.c_str());
        ImGui::EndChild();
        if (rui_aligned_button("Copy report"))
            ImGui::SetClipboardText(v.inspector.c_str());
        RSR_TUT_TARGET("reinterface.report.copy");
        ImGui::SameLine();
        if (rui_aligned_button("Close"))
            ImGui::CloseCurrentPopup();
        RSR_TUT_CONTROL("reinterface.report.close");
        ImGui::EndPopup();
    }
    ImGui::Separator();
    {
        // Single status strip; problems are tinted so they stand out from routine progress.
        std::string status = v.status;
        if (start && status == kRuiBegin)
        {
            const auto note = v.startPictures.note();
            status = note.empty() ? "Ready" : note;
        }
        const auto lowered = lower(start && v.status == kRuiBegin ? std::string() : status);
        const bool problem =
            lowered.find("fail") != std::string::npos || lowered.find("could not") != std::string::npos ||
            lowered.find("error") != std::string::npos || lowered.find("invalid") != std::string::npos ||
            lowered.find("unknown") != std::string::npos || lowered.find("must") != std::string::npos ||
            lowered.find("expected") != std::string::npos;
        {
            const float line = ImGui::GetTextLineHeight();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            ImGui::Dummy({line, line});
            rui_look::dl()->AddCircleFilled({at.x + line * .5f, at.y + line * .5f}, line * .22f,
                                            problem ? rui_look::kRed : rui_look::kGreen);
            ImGui::SameLine();
        }
        if (problem)
            ImGui::TextColored({1.f, .48f, .45f, 1.f}, "%s", status.c_str());
        else
            ImGui::TextDisabled("%s", status.c_str());
        RSR_TUT_TARGET("reinterface.status");
    }
    ImGui::PopFont();
    ImGui::PopID();
}
