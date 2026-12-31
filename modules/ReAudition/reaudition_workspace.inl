using String = std::string;
static constexpr ImU32 gold = IM_COL32(212, 167, 60, 255), blue = IM_COL32(106, 185, 223, 255),
                       green = IM_COL32(141, 205, 133, 255), red = IM_COL32(224, 95, 95, 255);
static constexpr ImU32 ink = IM_COL32(228, 225, 216, 255), grid = IM_COL32(35, 35, 39, 255),
                       dark = IM_COL32(12, 12, 14, 255);
static constexpr const char *filters[] = {"ParametricEQ", "Highpass", "Lowpass", "Bandpass"};
struct Band
{
    float hz = 1000, gain = 0, q = .8f, width = 400;
    int type = 0;
};
struct Curve
{
    std::vector<Band> bands = {{}};
};
struct Param
{
    const char *name;
    float value, lo, hi;
};
struct Effect
{
    String name;
    std::vector<Param> params;
    bool bypass = false, side = false, negative = false, swap = false;
    String impulse;
    Curve a, b;
    std::vector<Param> other;
    const Curve &curve() const { return swap ? b : a; }
    Curve &curve() { return swap ? b : a; }
};
const std::vector<Effect> library = {
    {"Gate",
     {{"Threshold dB", -60, -96, 0},
      {"Hysteresis dB", -3, -96, 0},
      {"Closed dB", -96, -96, 0},
      {"Open dB", 0, gainFloorDb, gainCeilDb},
      {"Attack ms", 10, 0, 500},
      {"Hold ms", 0, 0, 500},
      {"Release ms", 120, 0, 2000}}},
    {"EQ", {}},
    {"Compress",
     {{"Threshold dB", -18, -96, 0},
      {"Ratio", 4, 1, 30},
      {"Attack ms", 20, 0, 500},
      {"Release ms", 120, 0, 2000},
      {"Hold ms", 0, 0, 500},
      {"Max GR dB", -24, -96, 0},
      {"Lookahead ms", 2, 0, 50}}},
    {"GainBlock", {{"Make-up dB", 3, gainFloorDb, gainCeilDb}}},
    {"Waveshaper",
     {{"Midpoint", .5f, 0, 1},
      {"Rail", .8f, 0, 1},
      {"Mid gain dB", -6, gainFloorDb, gainCeilDb},
      {"Base dB", -12, gainFloorDb, gainCeilDb}}},
    {"Delay", {{"Time ms", 125, 0, 2000}, {"Feedback", .4f, 0, 1}, {"Feedforward", .6f, 0, 1}}},
    {"Reverb", {{"Pre-delay s", .02f, 0, 1}, {"Decay s", 1.5f, 0, 12}, {"Damping", .5f, 0, 1}}},
    {"Lowpass", {{"Cutoff Hz", 1200, 20, 24000}}},
    {"Highpass", {{"Cutoff Hz", 120, 20, 24000}}},
    {"Bandpass", {{"Center Hz", 2000, 20, 24000}, {"Width Hz", 400, 1, 24000}}},
    {"LFE Lowpass", {{"Cutoff Hz", 120, 20, 24000}, {"Iterations", 2, 1, 8}}},
    {"Convolver", {}},
    {"Flanger", {{"Rate Hz", 11, 0, 30}, {"Depth", .5f, 0, 1}, {"Feedback", .3f, 0, 1}}},
    {"Chorus", {{"Delay ms", 20, 0, 200}, {"Rate Hz", 2, 0, 30}, {"Depth", .5f, 0, 1}}}};
// Library slot of a Miles effect, resolved by its name so no caller depends on the table order.
// A missing name is a programming error in the table above, so it fails when the page is built.
int libraryIndex(std::string_view name) const
{
    for (size_t i = 0; i < library.size(); ++i)
        if (library[i].name == name)
            return int(i);
    std::fprintf(stderr, "ReAudition effect library has no \"%.*s\"\n", int(name.size()), name.data());
    std::abort();
}
const int fxGate = libraryIndex("Gate"), fxEq = libraryIndex("EQ"), fxCompress = libraryIndex("Compress"),
          fxGainBlock = libraryIndex("GainBlock"), fxWaveshaper = libraryIndex("Waveshaper"),
          fxDelay = libraryIndex("Delay"), fxReverb = libraryIndex("Reverb"), fxLowpass = libraryIndex("Lowpass"),
          fxHighpass = libraryIndex("Highpass"), fxBandpass = libraryIndex("Bandpass"),
          fxLfeLowpass = libraryIndex("LFE Lowpass"), fxConvolver = libraryIndex("Convolver"),
          fxFlanger = libraryIndex("Flanger"), fxChorus = libraryIndex("Chorus");
struct Path
{
    String name = "Main";
    float gain = 0;
    std::vector<Effect> fx;
};
struct Channel
{
    bool mute = false, solo = false;
    float send = -12, route = 0, pan = 0;
    String target;
    std::vector<Path> paths = {{}};
    int lane = 0, slot = 0;
    Path &current() { return paths[lane]; }
};
std::map<String, Channel> channels;
auto &levels()
{
    return buses;
}
int busIndex = 0;
Channel &channel()
{
    return channels[buses.empty() ? String{} : levels()[busIndex].first];
}
struct Clip
{
    String name;
    float start = 0, end = 0, fadeIn = 0, fadeOut = 0, gain = 0, pitch = 0, random = 0, delay = 0, overlap = .015f,
          weight = 25, slip = 0, stretch = 1, highpass = 0;
    int loops = 1, shape = 0;
    bool reverse = false, chosen = false, applied = false;
    String file;
    size_t asset = SIZE_MAX;
    static float fadeGain(int shape, float t)
    {
        return shape == 1 ? std::sqrt(t) : shape == 2 ? t * t : shape == 3 ? t * t * (3 - 2 * t) : t;
    }
};
std::vector<Clip> clips, undo;
struct Action
{
    String kind = "Play", target;
    float delay = 0, value = 0.f, x = 0, y = 0;
    std::vector<String> sounds, routes;
    bool fromBank = false;
    String owner;
    std::vector<String> busIds, settings;
    std::shared_ptr<J> record;
    bool hasDelay() const { return !record || record->HasMember("start_delay_ms"); }
};
enum class FlowPart
{
    Event,
    Action,
    Target,
    Bus,
    Output
};
struct FlowSelection
{
    FlowPart part = FlowPart::Action;
    int event = -1, index = -1;
    String name;
} flowSelection;
void selectFlow(FlowPart part, int index = -1, String name = {})
{
    flowSelection = {part, selected, index, std::move(name)};
    studioDetails = true;
}
void syncFlow()
{
    if (flowSelection.event != selected)
    {
        flowSelection = {FlowPart::Action, selected};
    }
}
std::map<int, std::vector<Action>> actions;
std::set<int> flowRequested;
int flowPending = -1;
void receiveFlow(const J &d)
{
    int index = flowPending;
    flowPending = -1;
    if (index < 0 || index >= int(events.size()) || !stock || str(d, "source") != source ||
        str(d, "event") != events[index] || !d.HasMember("actions") || !d["actions"].IsArray())
        return;
    auto &list = actions[index];
    size_t pos = 0;
    for (auto &row : d["actions"].GetArray())
    {
        Action item{str(row, "kind"), str(row, "target")};
        item.fromBank = true;
        item.owner = str(row, "event");
        auto &record = row["native"];
        item.record = std::make_shared<J>();
        item.record->CopyFrom(record, item.record->GetAllocator());
        for (auto &id : row["bus_ids"].GetArray())
            item.busIds.emplace_back(id.GetString());
        for (auto &line : row["settings"].GetArray())
            item.settings.emplace_back(line.GetString());
        if (record.HasMember("start_delay_ms") && record["start_delay_ms"].IsNumber())
            item.delay = record["start_delay_ms"].GetFloat();
        for (auto &name : row["sounds"].GetArray())
            item.sounds.emplace_back(name.GetString());
        for (auto &key : row["routes"].GetArray())
            item.routes.emplace_back(key.GetString());
        // Restore saved positions without duplicating actions from a studio sidecar.
        if (pos < list.size() &&
            (list[pos].kind == item.kind ||
             (item.kind == "Native noop" && list[pos].kind.starts_with("Native noop #"))) &&
            (list[pos].target == item.target || list[pos].target.starts_with("Opcode ")))
        {
            item.x = list[pos].x;
            item.y = list[pos].y;
            list[pos] = std::move(item);
        }
        else
            list.insert(list.begin() + pos, std::move(item));
        ++pos;
    }
}
// Miles bank events are owned by the service; native decode then only supplies the raw sounds.
bool milesEvents() const
{
    return stock && native.ids.empty();
}
bool eventsDecoded() const
{
    return native.decode && !milesEvents();
}
String audition() const
{
    return !events.empty() && (eventsDecoded() ? eventPreview : tab != 1) ? events[selected]
           : clips.empty()                                                ? String{}
                                                                          : clips[clip].name;
}
// Main view tabs by index of tab; the capture view (RUT_REVERB_VIEW) names them the same way.
static constexpr const char *viewTabs[] = {"Event", "Sound", "Flow", "DSP chains", "Batch"};
int left = 0, tab = 3, clip = 0, band = 2, view = 2, inspector = 0, actionIndex = 0, range = 0;
bool mix = false, lanes = false, sheet = false, loop = false, running = false, paused = false, preview = false,
     expanded = false, measured = false, post = true, snap = false, notes = true, matrix = false, ripple = false,
     zero = false, razor = false, dynamic = false, commands = false, after = false, curves = false;
String search, query, bank, voice, output, message, profile, presetName, rename;
float cursor = 0, duration = 0.f, zoom = 1, markIn = 0, markOut = 0.f, history[160] = {}, live = 0.f;
bool studioDetails = true;
int tick = 0;
#include "reaudition_controls.inl"
static bool matches(const String &name, const String &term)
{
    return std::search(name.begin(), name.end(), term.begin(), term.end(),
                       [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); }) !=
               name.end() ||
           term.empty();
}
#include "reaudition_audio.inl"
#include "reaudition_render.inl"
void loadSession(const J &d)
{
    resetStudio();
    flowPending = -1;
    flowRequested.clear();
    eventLinked = {};
    flowSelection = {};
    audio = {};
    duration = markOut = 0.f;
    markIn = 0;
    running = paused = false;
    cursor = 0;
    left = 1;
    tab = 0;
    recent.clear();
    channels.clear();
    clips.clear();
    actions.clear();
    undo.clear();
    clip = actionIndex = 0;
    bank = d.HasMember("bank") ? str(d, "bank") : "";
    if (d.HasMember("sources") && d["sources"].IsArray())
        for (auto &v : d["sources"].GetArray())
            if (v.IsString())
                clips.push_back({v.GetString()});
    sourceRoutes.clear();
    if (d.HasMember("layers") && d["layers"].IsObject())
    {
        auto &layers = d["layers"];
        for (int i = 0; i < int(events.size()); i++)
        {
            auto it = layers.FindMember(events[i].c_str());
            if (it == layers.MemberEnd() || !it->value.IsArray())
                continue;
            for (auto &row : it->value.GetArray())
            {
                if (!row.IsArray() || row.Size() != 3 || !row[0].IsString())
                    continue;
                if (row[2].IsString())
                    sourceRoutes.emplace(row[0].GetString(), row[2].GetString());
                actions[i].push_back({"Play", row[0].GetString(), row[1].IsNumber() ? row[1].GetFloat() : 0.f});
            }
        }
    }
    if (!clips.empty())
        clips.front().chosen = true;
    if (!stock && !clips.empty() && d.HasMember("files") && d["files"].IsArray() && d["files"].Size() == clips.size())
    {
        std::vector<String> files;
        for (auto &v : d["files"].GetArray())
        {
            if (!v.IsString() || !v.GetStringLength())
                return;
            clips[files.size()].asset = files.size();
            clips[files.size()].file = clips[files.size()].name;
            files.emplace_back(v.GetString());
        }
        native.decode = [files = std::move(files)](size_t id) {
            auto result = Audio::read(files.at(id));
            if (!result.error.empty())
                throw Error(result.error);
            return result;
        };
        tab = 1;
        left = 0;
    }
}
bool missingEvent = false;
void chooseEvent()
{
    missingEvent = false;
    eventPreview = !native.ids.empty();
    if (!eventsDecoded() || eventPreview)
        return;
    auto &list = actions[selected];
    for (int i = 0; !list.empty() && i < int(clips.size()); ++i)
        if (clips[i].name == list.front().target)
        {
            clip = i;
            return;
        }
    stop();
    requested = decodedId = SIZE_MAX;
    audio = {};
    processed = {};
    duration = markOut = 0;
    notice = "The sound of this event is not in this bank. Open the bank that holds it to hear it.";
    missingEvent = true;
}
// Miles events stay service auditions; the waveform shows the event's own sound. The service flow lists each
// Play action's sounds by the bank's source names, the same string-table names the native read gives the
// clip list, so the link follows the bank itself. Flow, native read and selection land in any order, so the
// link is polled until the selected event's flow has arrived and its sound decode has been requested.
struct EventLink
{
    int event = -1;
    size_t actions = SIZE_MAX, clips = SIZE_MAX;
    bool operator==(const EventLink &) const = default;
};
EventLink eventLinked;
int eventSoundClip(int event) const
{
    auto found = actions.find(event);
    if (found == actions.end())
        return -1;
    std::map<std::string_view, int> wanted;
    for (const auto &action : found->second)
    {
        for (const auto &name : action.sounds)
            wanted.emplace(name, int(wanted.size()));
        if (action.sounds.empty() && action.kind == "Play" && !action.target.empty())
            wanted.emplace(action.target, int(wanted.size()));
    }
    // The first Play sound in action order that the bank holds.
    int best = -1, rank = std::numeric_limits<int>::max();
    for (int i = 0; i < int(clips.size()) && !wanted.empty(); ++i)
        if (auto it = wanted.find(clips[i].name); it != wanted.end() && it->second < rank)
        {
            best = i;
            rank = it->second;
            if (!rank)
                break;
        }
    return best;
}
bool eventFlowArrived(int event) const
{
    return flowRequested.contains(event) && flowPending != event;
}
EventLink eventLinkKey() const
{
    auto found = actions.find(selected);
    return {selected, found == actions.end() ? 0 : found->second.size(), clips.size()};
}
// True while the selected Miles event's flow, the native read or the sound link has still to land.
bool eventLinkPending() const
{
    return milesEvents() && selected >= 0 && selected < int(events.size()) &&
           (opening.valid() || !eventFlowArrived(selected) || (native.decode && tab != 1 && eventLinked != eventLinkKey()));
}
void pollEventLink()
{
    if (!milesEvents() || !native.decode || tab == 1 || running || !busy.empty() || selected < 0 ||
        selected >= int(events.size()) || !eventFlowArrived(selected))
        return;
    const auto key = eventLinkKey();
    if (eventLinked == key)
        return;
    eventLinked = key;
    if (int i = eventSoundClip(selected); i >= 0)
    {
        if (i != clip || decodedId != clips[i].asset || audio.pcm.empty())
        {
            clip = i;
            selectBankAudio(false);
        }
        return;
    }
    // Nothing this event plays is a source of this bank: show no waveform rather than another sound's.
    requested = decodedId = SIZE_MAX;
    audio = {};
    processed = {};
    duration = markOut = 0;
    notice = "This event plays no sound from this bank. Open the bank that holds its sound to hear it.";
}
void play()
{
    if (!busy.empty())
        return;
    if (missingEvent)
        return;
    // Event auditions go to the Miles service; raw sounds decode locally.
    const bool serviceEvent = milesEvents() && !events.empty() && tab != 1;
    if (!serviceEvent && native.decode && !localPreview())
    {
        selectBankAudio(true);
        return;
    }
    if (!serviceEvent && localPreview())
    {
        startPreview(range ? markIn : 0);
        return;
    }
    if (events.empty())
        return;
    if (!events.empty())
    {
        busy = "play";
        notice.clear();
        service().send("play", {{"event", events[selected]}}, {}, 0, {}, {{"level_db", auditionLevel}},
                       {{"normalize", auditionNormalize}});
    }
    cursor = range ? markIn : 0;
    running = true;
    paused = false;
}
void restore()
{
    if (!undo.empty())
    {
        clips.swap(undo);
        clip = std::min(clip, int(clips.size()) - 1);
    }
}
void stop()
{
    device.close();
    peak = 0;
    playDecoded = false;
    if (!events.empty() && !eventsDecoded())
        service().send("stop");
    running = paused = false;
    cursor = 0;
}
#include "reaudition_export.inl"
// A name the service takes and nothing uses yet: Save copy writes a new file beside the project (its
// sources are named relative to it), Compile bank writes a new folder.
String freeDestination(const fs::path &folder, bool copy) const
{
    const auto stem = path_text(fs::u8path(projectFile).stem(), false) + (copy ? "_copy" : "_bank");
    std::error_code error;
    for (int i = 1;; ++i)
    {
        const auto file = folder / fs::u8path(stem + (i > 1 ? "_" + std::to_string(i) : "") + (copy ? ".json" : ""));
        if (!fs::exists(file, error))
            return path_text(file, false);
    }
}
void task(const char *cmd)
{
    // Keys come here at any time; the buttons are off then.
    if (stock || events.empty() || !busy.empty())
    {
        notice = busy.empty() ? "Open a Miles project, bank or WAV first." : "Still at work. Try again when it is done.";
        return;
    }
    const bool copy = String(cmd) == "save";
    if (copy || String(cmd) == "export")
    {
        const auto named = fs::u8path(destination);
        std::error_code error;
        if (destination.empty() || matches(path_text(named.extension(), false), ".json") != copy ||
            fs::exists(named, error))
            destination = freeDestination(fs::u8path(projectFile).parent_path(), copy);
    }
    busy = cmd;
    notice.clear();
    if (native.decode && busy != "save")
    {
        prepareBank(cmd);
        return;
    }
    service().send(cmd, {{"path", destination}, {"studio", studioState()}});
}
enum class Drawer
{
    Closed,
    Project,
    Banks
};
Drawer drawer = Drawer::Closed;
void bankRows()
{
    using namespace ImGui;
    if (scanning.valid())
        TextDisabled("Looking for Miles banks...");
    else if (foundBanks.empty())
        TextWrapped("No Miles banks found. Add a game under Settings, or open a bank file from the Project panel.");
    BeginDisabled(!busy.empty());
    PushID("discovered");
    fs::path group;
    for (const auto &entry : foundBanks)
    {
        auto folder = entry.path.parent_path();
        if (group != folder)
        {
            group = folder;
            TextDisabled("%s", entry.install.c_str());
            SetItemTooltip("%s", path_text(folder, false).c_str());
        }
        auto filename = path_text(entry.path, false);
        PushID(filename.c_str());
        auto pos = GetCursorScreenPos();
        auto count =
            entry.events < 0 ? String{} : std::to_string(entry.events) + (entry.events == 1 ? " event" : " events");
        float reserve = count.empty() ? 0.f : CalcTextSize(count.c_str()).x + 8;
        if (pick(path_text(entry.path.filename(), false).c_str(), source == filename, -1, Icon::List, 29, reserve) &&
            confirmReplace(GetActiveWindow()))
        {
            path = filename;
            ship = path_text(folder, false);
            project.clear();
            search.clear();
            drawer = Drawer::Closed;
            open();
        }
        if (reserve)
            labelAt({GetItemRectMax().x - reserve, pos.y}, reserve - 5, 29, count, muted, 1);
        SetItemTooltip("%s", filename.c_str());
        PopID();
    }
    PopID();
    EndDisabled();
}
// Choosing a file opens it, so it is 1 step like a file dropped on the page.
void openPicked()
{
    const auto file = universal_internal::pick(false);
    if (file.empty() || !confirmReplace(GetActiveWindow()))
        return;
    path = file;
    open();
}
void projects()
{
    using namespace ImGui;
    BeginDisabled(!busy.empty());
    if (drawer == Drawer::Project)
    {
        if (pick("Browse", false, 0, Icon::Folder))
            openPicked();
        SetItemTooltip("Choose a Miles project (.json), a bank (.mbnk) or a WAV file and open it");
        next();
        SetNextItemWidth(-224);
        bool enter = InputTextWithHint("##file", "Drop a Miles project, bank or WAV here, or type its path", &path,
                                       ImGuiInputTextFlags_EnterReturnsTrue);
        RSR_TUT_TARGET("reaudition.sound.drawer.path");
        next();
        const bool openPressed = pick("Open");
        RSR_TUT_TARGET("reaudition.sound.drawer.open");
        if ((openPressed || enter) && !path.empty() && confirmReplace(GetActiveWindow()))
            open();
        next();
        if (pick(analysis.valid() ? "Analysing" : "Analyse WAV") && busy.empty() && !analysis.valid() && confirmReplace(GetActiveWindow()))
            readWave();
        if (!projectFile.empty())
        {
            if (pick("Save preview settings"))
                saveStudio();
            RSR_TUT_TARGET("reaudition.sound.drawer.save_settings");
        }

        if (profileEdit)
        {
            InputText("Target profile", &profile);
            next();
            if (pick("Done"))
                profileEdit = false;
        }
        if (BeginTable("open options", 3))
        {
            auto field = [](const char *title, const char *help, String &value) {
                TableNextColumn();
                TextDisabled("%s", title);
                SetNextItemWidth(-1);
                InputTextWithHint((String("##") + title).c_str(), title, &value);
                SetItemTooltip("%s", help);
            };
            field("Game audio folder", "The game's audio folder. Empty uses the one of the game that is set up.", ship);
            field("Game's Miles project", "The audio.mprj of the game. Empty uses the one in the audio folder.", project);
            field("Voice language", "Language of the voice lines in a game bank, such as english", language);
            field("Event name for a WAV", "Empty uses the name of the WAV file", eventName);
            field("Bank name for a WAV", "Empty uses the event name", bankName);
            field("Bus number for a WAV", "A WAV with a bus number becomes an event you can compile. Without it the WAV only opens for preview.", wavBus);
            EndTable();
        }
    }
    TextWrapped("%s   %s   %zu events   %zu sources   %s", source.c_str(), bank.c_str(), events.size(), clips.size(),
                stock ? "Read only" : "");
    if (drawer == Drawer::Banks)
    {
        if (pick("Bank contents"))
        {
            left = 1;
            mixTree = true;
            drawer = Drawer::Closed;
            search.clear();
        }
        next();
        if (pick("Sources"))
        {
            left = 0;
            mixTree = true;
            drawer = Drawer::Closed;
            search.clear();
        }
        next();
        Text("%s", stock ? "Bank of the game" : bank.c_str());
        if (stock || events.empty())
            TextWrapped("%s", stock ? "A bank of the game is read only. Open a Miles project to save a copy or compile a bank."
                                    : "Open a Miles project to save a copy or compile a bank.");
        BeginDisabled(stock || events.empty());
        SetNextItemWidth(-320);
        InputTextWithHint("##dest", "Empty picks a free name beside the project", &destination);
        RSR_TUT_TARGET("reaudition.sound.drawer.destination");
        next();
        if (pick("Validate"))
            task("validate");
        SetItemTooltip("Compiles to a temporary folder to find mistakes, then removes it");
        RSR_TUT_TARGET("reaudition.sound.drawer.validate");
        next();
        if (pick("Save copy"))
            task("save");
        SetItemTooltip("Writes the project to a new .json file beside it");
        RSR_TUT_TARGET("reaudition.sound.drawer.save_copy");
        next();
        if (pick("Compile bank"))
            task("export");
        SetItemTooltip("Compiles the bank into a new folder");
        RSR_TUT_TARGET("reaudition.sound.drawer.compile");
        EndDisabled();
        bankRows();
    }
    EndDisabled();
}
#include "reaudition_dsp.inl"
#include "reaudition_timeline.inl"
#include "reaudition_state.inl"
std::vector<int> recent;
bool tree = true, renameFocus = false;
std::map<String, bool> sourceGroups;
bool sourcesOpen = true, expandedTransport = true;
#include "reaudition_lane_browser.inl"
#include "reaudition_lane_controls.inl"
// Browser row selection; the capture selection (captureStep) uses the same path.
void pickSound(int i, bool start)
{
    clip = i;
    eventPreview = false;
    if (native.decode)
        selectBankAudio(start);
    clips[i].chosen = true;
    tab = 1;
    mix = false;
}
void pickEvent(int i, bool start)
{
    std::erase(recent, i);
    recent.insert(recent.begin(), i);
    if (recent.size() > 6)
        recent.pop_back();
    selected = i;
    chooseEvent();
    actionIndex = 0;
    if (!mix)
        tab = 0;
    if (eventsDecoded() && !missingEvent)
        selectBankAudio(start);
    else if (start)
        play();
}
void browser()
{
    using namespace ImGui;
    const char *tabs[] = {"Audio", "Events", "Buses", "Library"};
    if (ui::segmented("browser tabs", &left, tabs, 4, nullptr, nullptr, GetContentRegionAvail().x))
        search.clear();
    SetNextItemWidth(-40);
    InputTextWithHint("##filter", left == 0 ? "Filter sources and events" : "Filter", &search);
    RSR_TUT_STRING("reaudition.sound.left.filter", &search);
    next();
    if (ui::icon_button("add", Icon::Plus, "Add"))
    {
        if (left == 0 || left == 1)
            drawer = Drawer::Project;
        if (left == 3)
        {
            sheet = true;
            mix = false;
            tab = 3;
        }
        if (left == 2)
        {
            sheet = true;
            tab = 3;
            mix = false;
        }
    }
    RSR_TUT_CONTROL("reaudition.sound.left.add");
    if (buses.empty() && left == 3)
        return;
    if (left == 3)
    {
        ui::section_title("Recent");
        for (int i : recent)
            if (i < int(events.size()) && pick(events[i].c_str(), false, -1))
            {
                selected = i;
                chooseEvent();
                actionIndex = 0;
                if (eventsDecoded() && !missingEvent)
                    selectBankAudio(true);
                else if (!missingEvent)
                    play();
                break;
            }
        ui::section_title("Effects");
        effects();
        return;
    }
    if (left == 1)
    {
        toggle("Preview on click", preview);
        RSR_TUT_TARGET("reaudition.sound.left.preview_click");
        TextDisabled("%zu events", events.size());
    }
    if (left == 2)
    {
        if (pick(buses.empty() ? "No buses. Open a Miles project or bank to see them." : "Output buses", false, -1,
                 tree ? Icon::ChevronDown : Icon::ChevronRight))
            tree = !tree;
    }
    bool hierarchy = left == 0 && search.empty();
    if (hierarchy)
    {
        PushID("source root");
        if (pick(bank.empty() ? "Audio sources" : bank.c_str(), false, -1,
                 sourcesOpen ? Icon::ChevronDown : Icon::ChevronRight, 24))
            sourcesOpen = !sourcesOpen;
        PopID();
    }
    if (left == 2 && !tree)
        return;
    auto &names = events;
    int size = left == 0 ? int(clips.size()) : left == 1 ? int(names.size()) : int(levels().size());
    auto nameAt = [&](int i) -> const String & {
        return left == 0 ? clips[i].name : left == 1 ? names[i] : levels()[i].first;
    };
    std::vector<int> filtered;
    if (!search.empty())
        for (int i = 0; i < size; i++)
            if (matches(nameAt(i).empty() ? "Master" : nameAt(i), search))
                filtered.push_back(i);
    // Keep source indices intact for drag payloads and native bank playback.
    // Negative entries denote a group heading, encoded by its first source.
    std::map<String, std::vector<int>> groups;
    if (hierarchy && sourcesOpen)
    {
        for (int i = 0; i < size; ++i)
        {
            auto key = takeStem(nameAt(i));
            if (!key.empty())
                groups[key].push_back(i);
        }
        for (int i = 0; i < size; ++i)
        {
            auto key = takeStem(nameAt(i));
            if (key.empty() || groups[key].size() == 1)
            {
                filtered.push_back(i);
                continue;
            }
            auto &members = groups[key];
            if (members.front() != i)
                continue;
            filtered.push_back(-1 - i);
            bool current = std::find(members.begin(), members.end(), clip) != members.end();
            auto &open = sourceGroups.try_emplace(key, current).first->second;
            if (open)
            {
                auto first = filtered.size();
                filtered.insert(filtered.end(), members.begin(), members.end());
                std::sort(filtered.begin() + first, filtered.end(),
                          [&](int a, int b) { return nameAt(a) < nameAt(b); });
            }
        }
    }
    bool useList = hierarchy || !search.empty();
    ImGuiListClipper rows;
    rows.Begin(useList ? int(filtered.size()) : size);
    // Up/Down arrows move the selection through the visible list and audition like a click.
    int arrowTarget = -1;
    if (left <= 1 && IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !GetIO().WantTextInput)
    {
        int step = (IsKeyPressed(ImGuiKey_DownArrow) ? 1 : 0) - (IsKeyPressed(ImGuiKey_UpArrow) ? 1 : 0);
        if (step)
        {
            int current = left == 0 ? clip : selected, at = -1, count = useList ? int(filtered.size()) : size;
            for (int j = 0; j < count; ++j)
                if ((useList ? filtered[j] : j) == current)
                {
                    at = j;
                    break;
                }
            for (int j = at < 0 ? (step > 0 ? 0 : count - 1) : at + step; j >= 0 && j < count; j += step)
            {
                int v = useList ? filtered[j] : j;
                if (v < 0)
                    continue;
                arrowTarget = v;
                rows.IncludeItemByIndex(j);
                break;
            }
        }
    }
    while (rows.Step())
        for (int j = rows.DisplayStart; j < rows.DisplayEnd; j++)
        {
            int i = useList ? filtered[j] : j;
            if (i < 0)
            {
                auto key = takeStem(nameAt(-1 - i));
                auto &open = sourceGroups[key];
                auto &members = groups[key];
                bool current = std::find(members.begin(), members.end(), clip) != members.end();
                auto pos = GetCursorScreenPos();
                float span = GetContentRegionAvail().x;
                PushID(i);
                SetCursorPosX(GetCursorPosX() + 14);
                if (pick(key.c_str(), current, -1, open ? Icon::ChevronDown : Icon::ChevronRight, 25, 74))
                    open = !open;
                RSR_TUT_CONTROL_N("reaudition.sound.left.group.", key.c_str());
                labelAt({pos.x + span - 75, pos.y}, 71, 25,
                        mode == 'e'   ? "Sequence"
                        : mode == 'w' ? "Switch"
                                      : "Random",
                        muted, 1);
                SetItemTooltip("%zu sounds", members.size());
                PopID();
                continue;
            }
            PushID(i);
            String name = nameAt(i), badge;
            if (left == 2)
            {
                if (name.empty())
                    name = "Master";
                else
                    name = "    " + name;
                int count = 0;
                for (auto &pathItem : channels[nameAt(i)].paths)
                    count += int(pathItem.fx.size());
                if (count)
                    badge = std::to_string(count) + (count == 1 ? " effect" : " effects");
            }
            if (left == 0)
            {
                float seconds = clips[i].end - clips[i].start;
                if (seconds <= 0 && native.overviews.contains(clips[i].asset))
                    seconds = native.overviews.at(clips[i].asset).seconds;
                if (seconds > 0)
                    badge = number(seconds, "%.2f s");
            }
            if (left == 1 && actions.contains(i))
                badge = std::to_string(actions[i].size()) + " actions";
            if (left == 0)
            {
                if (hierarchy)
                {
                    auto group = groups.find(takeStem(name));
                    SetCursorPosX(GetCursorPosX() + (group != groups.end() && group->second.size() > 1 ? 36 : 14));
                }
                auto origin = GetCursorScreenPos();
                if (InvisibleButton("check", {21, 25}))
                    clips[i].chosen = !clips[i].chosen;
                RSR_TUT_CONTROL_N("reaudition.sound.left.check.", name.c_str());
                auto d = GetWindowDrawList();
                if (clips[i].chosen || IsItemHovered())
                    ui::draw_icon(d, clips[i].chosen ? Icon::Check : Icon::Plus, {origin.x + 11, origin.y + 12}, 14,
                                  clips[i].chosen ? gold : ink);
                SetItemTooltip("Include in lanes and batch");
                next();
            }
            auto rowPos = GetCursorScreenPos();
            float rowWidth = GetContentRegionAvail().x;
            const bool arrowed = i == arrowTarget;
            if (arrowed)
                SetScrollHereY();
            const bool picked =
                pick(name.c_str(),
                     i == (left == 0   ? clip
                           : left == 1 ? selected
                                       : busIndex),
                     -1,
                     left == 0   ? Icon::Wave
                     : left == 1 ? Icon::Play
                                 : Icon::Sliders,
                     25,
                     badge.empty() ? 0.f
                     : left == 0   ? 49.f
                                   : 71.f);
            RSR_TUT_CONTROL_N("reaudition.sound.left.row.", nameAt(i).c_str());
            if (picked || arrowed)
            {
                if (left == 0)
                    pickSound(i, preview);
                if (left == 1)
                    pickEvent(i, preview);
                if (left == 2)
                {
                    busIndex = i;
                    if (!mix)
                        tab = 3;
                }
            }
            if (!badge.empty())
                labelAt({rowPos.x + rowWidth - (left == 0 ? 54 : 74), rowPos.y}, left == 0 ? 50 : 70, 25, badge,
                        tint(ink, .55f), 1);
            if (left == 0 && BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
            {
                SetDragDropPayload("RVSOUND", &i, sizeof i);
                EndDragDropSource();
            }
            PopID();
        }
    if (left == 0 && search.empty())
    {
        if (studioConsole && tab == 2 && !recent.empty())
        {
            ui::section_title("Recent from Library", int(recent.size()));
            for (int i : recent)
            {
                if (i < 0 || i >= int(events.size()))
                    continue;
                PushID(i + size);
                auto row = GetCursorScreenPos();
                float span = GetContentRegionAvail().x;
                if (InvisibleButton("recent event", {std::max(1.f, span), 36}))
                {
                    selected = i;
                    chooseEvent();
                    actionIndex = 0;
                    if (eventsDecoded() && !missingEvent)
                        selectBankAudio(preview);
                    else if (!missingEvent && preview)
                        play();
                }
                auto d = GetWindowDrawList();
                if (selected == i || IsItemHovered())
                    d->AddRectFilled(row, GetItemRectMax(), selected == i ? tint(gold, .15f) : ui::tok().hover, 4);
                const Clip *sound = i == selected && !clips.empty() ? &previewClip() : nullptr;
                if (!sound)
                    if (auto found = actions.find(i); found != actions.end() && !found->second.empty())
                    {
                        auto &name = found->second.front().target;
                        auto it = std::find_if(clips.begin(), clips.end(), [&](auto &v) { return v.name == name; });
                        if (it != clips.end())
                            sound = &*it;
                    }
                if (sound && sound->end > sound->start)
                {
                    waveStrip(*sound, {row.x + 6, row.y + 6}, 58, 24);
                    labelAt({row.x + 72, row.y + 17}, span - 76, 18, number(sound->end - sound->start, "%.2f s"),
                            muted);
                }
                else
                    ui::draw_icon(d, Icon::Play, {row.x + 35, row.y + 18}, 16, muted);
                labelAt({row.x + 72, row.y}, span - 76, sound ? 18 : 36, events[i], ink);
                SetItemTooltip("%s", events[i].c_str());
                PopID();
            }
            return;
        }
        ui::section_title("Events", int(events.size()));
        for (int i = 0; i < std::min(5, int(events.size())); ++i)
        {
            PushID(i + size);
            auto row = GetCursorScreenPos();
            float span = GetContentRegionAvail().x;
            if (pick(events[i].c_str(), selected == i, -1, Icon::Play, 25, 72))
            {
                selected = i;
                chooseEvent();
                actionIndex = 0;
                if (eventsDecoded() && !missingEvent)
                    selectBankAudio(preview);
                tab = 0;
                mix = false;
            }
            if (auto found = actions.find(i); found != actions.end())
                labelAt({row.x + span - 76, row.y}, 72, 25, std::to_string(found->second.size()) + " actions", muted,
                        1);
            PopID();
        }
        ui::section_title("Banks");
        if (!bank.empty())
        {
            if (pick(bank.c_str(), false, -1, Icon::List))
                drawer = Drawer::Banks;
            TextDisabled("      %zu events   %zu sources", events.size(), clips.size());
        }
        bankRows();
    }
}
int mode = 0, avoid = 0;
float distance = 1;
bool emitter = false, normalize = false, shuffle = false;
// Audition-only monitoring: independent of the export Normalize flag.
bool auditionNormalize = true;
float auditionLevel = -18.f;
bool profileEdit = false;
bool pinPlay = false;
bool advanced = false, transitions = false, infinite = false;
float crossfade = 0;
String transitionTo, formatName;
#include "reaudition_eq.inl"
void flowField(const char *label, const String &value)
{
    using namespace ImGui;
    float right = GetCursorPosX() + GetContentRegionAvail().x - CalcTextSize(value.c_str()).x;
    TextDisabled("%s", label);
    if (right > GetCursorPosX() + CalcTextSize(label).x + 12)
        SameLine(right);
    TextWrapped("%s", value.c_str());
}
void nativeField(String label, const rapidjson::Value &v)
{
    using namespace ImGui;
    if (label == "action" || label == "opcode" || label == "native_opcode")
        return;
    std::replace(label.begin(), label.end(), '_', ' ');
    if (!label.empty())
        label[0] = char(std::toupper(static_cast<unsigned char>(label[0])));
    if (v.IsArray() || v.IsObject())
    {
        int count = v.IsArray() ? int(v.Size()) : int(v.MemberCount());
        if (TreeNode(label.c_str(), "%s (%d)", label.c_str(), count))
        {
            if (v.IsArray())
            {
                int i = 0;
                for (auto &entry : v.GetArray())
                    nativeField(std::to_string(++i), entry);
            }
            else
            {
                for (auto m = v.MemberBegin(); m != v.MemberEnd(); ++m)
                    nativeField(m->name.GetString(), m->value);
            }
            TreePop();
        }
    }
    else
    {
        rapidjson::StringBuffer buf;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buf);
        v.Accept(writer);
        flowField(label.c_str(), v.IsString() ? v.GetString() : buf.GetString());
    }
}
bool inspectFlow()
{
    using namespace ImGui;
    auto &list = eventActions();
    const auto &sel = flowSelection;
    auto title = [&](const String &name, const char *type) {
        ui::push_font_semibold();
        TextWrapped("%s", name.c_str());
        ui::pop_font();
        ui::chip(type, ui::Tone::Warn, true);
        ui::section_title("General");
    };
    if (sel.part == FlowPart::Bus || sel.part == FlowPart::Output)
    {
        title(sel.name.empty() ? "Master" : sel.name, sel.part == FlowPart::Bus ? "Bus" : "Output");
        std::set<String> ids;
        for (auto &a : list)
            for (size_t i = 0; i < a.busIds.size(); ++i)
                if (a.routes[i] == sel.name && !a.busIds[i].empty())
                    ids.insert(a.busIds[i]);
        for (auto &id : ids)
            flowField("Bus ID", id);
        if (!stock && !sel.name.empty() && sel.name.find_first_not_of("0123456789") == String::npos)
            flowField("Bus ID", sel.name);
        if (pick("Open DSP chains"))
        {
            left = 2;
            tab = 3;
        }
        return true;
    }
    if (sel.part == FlowPart::Event || list.empty())
    {
        String name = events.empty() ? audition() : events[selected];
        title(name, "Event");
        int count = 0;
        for (auto &a : list)
            if (!a.fromBank || a.owner == name)
                ++count;
        if (flowPending == selected)
            TextDisabled("Loading actions...");
        else
            flowField("Actions", std::to_string(count));
        for (auto &a : list)
            if (a.owner == name && !a.settings.empty())
            {
                ui::section_title("Event settings");
                for (auto &line : a.settings)
                    TextWrapped("%s", line.c_str());
            }
        return true;
    }
    actionIndex = std::clamp(actionIndex, 0, int(list.size()) - 1);
    auto &a = list[actionIndex];
    if (sel.part == FlowPart::Target && a.kind == "Play" && (a.fromBank || !clips.empty()))
    {
        title(a.fromBank ? sel.name : clips[clip].name, "Sound");
        if (a.fromBank)
        {
            for (auto &route : a.routes)
                flowField("Output bus", route);
            return true;
        }
        if (!clips.empty())
            flowField("Output bus", flowRoute(&clips[clip]));
        if (pick("Open in Sound"))
            tab = 1;
        return false;
    }
    if (!a.fromBank)
        return false;
    title(a.kind, ("Action " + std::to_string(actionIndex + 1)).c_str());
    flowField("Event", a.owner);
    if (a.hasDelay())
        flowField("Pre-delay", number(a.delay, "%g ms"));
    if (!a.settings.empty())
    {
        for (auto &line : a.settings)
            TextWrapped("%s", line.c_str());
    }
    else if (a.sounds.empty())
        flowField("Target", a.target);
    for (auto &name : a.sounds)
        flowField("Sound", name);
    for (auto &route : a.routes)
        flowField("Output bus", route);
    ui::section_title("All values");
    PushID(a.record.get());
    for (auto m = a.record->MemberBegin(); m != a.record->MemberEnd(); ++m)
        nativeField(m->name.GetString(), m->value);
    PopID();
    return true;
}
void inspect()
{
    using namespace ImGui;
    const bool eventLanes = tab == 0 && !clips.empty() && lanes && eventEditor && !eventPreview;
    const bool graph = !mix && (tab == 2 || (tab == 0 && !eventLanes));
    if (graph)
    {
        syncFlow();
        if (inspectFlow())
            return;
    }
    if (!mix && tab == 4)
    {
        batchOps();
        return;
    }
    auto &c = channel();
    auto &fx = c.current().fx;
    if (mix)
    {
        ui::section_title("Audition deck");
        TextWrapped("%s", audition().c_str());
        if (duration > 0)
            Text("Length %.3f s", duration);
        if (pick("Import"))
            drawer = Drawer::Project;
        next();
        if (pick("Find event"))
        {
            left = 1;
            mixTree = true;
        }
        TextWrapped("Bank   %s", bank.c_str());
        toggle("Normalize", normalize);
        ui::section_title("DSP chain", int(fx.size()));
        for (int i = 0; i < int(fx.size()); i++)
        {
            PushID(i);
            card(fx[i], c.lane, i, GetContentRegionAvail().x, true);
            PopID();
        }
        if (!fx.empty())
        {
            auto &effect = fx[std::clamp(c.slot, 0, int(fx.size()) - 1)];
            plot(effect, 110, true);
            params(effect);
        }
    }
    if (!mix && tab == 3 && !fx.empty())
    {
        auto &e = fx[std::clamp(c.slot, 0, int(fx.size()) - 1)];
        if (e.name == "EQ")
            RSR_TUT_TARGET_WINDOW("reaudition.mix.eq_inspector");
        if (e.name == "EQ" && wideEq && eqSelected())
        {
            if (eqInspector(e))
                return;
        }
        else if (e.name == "EQ")
        {
            auto &bs = e.curve().bands;
            band = std::clamp(band, 0, int(bs.size()) - 1);
            AlignTextToFramePadding();
            ui::push_font_semibold();
            Text("BAND %d", band + 1);
            ui::pop_font();
            next();
            ui::chip(filters[bs[band].type], ui::Tone::Warn, true);
            next();
            if (ui::icon_button("add", Icon::Plus, "Add band") && bs.size() < 12)
            {
                bs.push_back({});
                band = int(bs.size()) - 1;
            }
            next();
            if (ui::icon_button("remove", Icon::Minus, "Remove band") && bs.size() > 1)
            {
                bs.erase(bs.begin() + band);
                band = 0;
            }
            auto &b = bs[band];
            bandTypes(bs[band]);
            bandSlider("Center", b.hz, 20, 24000, "%.0f Hz", true);
            bandSlider("Gain", b.gain, gainFloorDb, gainCeilDb, "%.1f dB");
            bandSlider("Q", b.q, .01f, 1, "%.2f");
            if (b.type == 3)
                edit("Width", b.width, 1, 24000);
            TextDisabled("Snap");
            next();
            if (pick("Off", !snap))
                snap = false;
            next();
            if (pick("Notes", snap))
                snap = true;
            next();
            toggle("Labels", notes);
            if (notes)
                rsr::ui::hint("Drag: center and gain   Wheel: Q   Right click: type");
            ui::section_title("Miles parameters");
            Text("Center   %.1f Hz\nGain     %.2f dB\nQ        %.2f", b.hz, b.gain, b.q);
            TextDisabled("20 to 24000 Hz\n-96 to 12 dB   Q 0.01 to 1");
        }
        else
        {
            ui::section_title(e.name.c_str());
            params(e);
        }
    }
    else if (!mix && tab != 3)
    {
        const bool soundSelected = graph && flowSelection.part == FlowPart::Target && !eventActions().empty() &&
                                   eventActions()[actionIndex].kind == "Play";
        if (!soundSelected && (tab != 1 || (lanes && studioConsole)) && !eventActions().empty())
        {
            auto &list = eventActions();
            actionIndex = std::clamp(actionIndex, 0, int(list.size()) - 1);
            auto &a = list[actionIndex];
            if (a.fromBank)
            {
                inspectFlow();
                return;
            }
            ui::section_title("Action");
            for (auto label : {"Play", "Switch", "Set RTPC", "Break"})
            {
                if (pick(label, a.kind == label))
                    a.kind = label;
                RSR_TUT_CONTROL_N("reaudition.sound.inspector.action.", label);
                if (String(label) == "Play" || String(label) == "Set RTPC")
                    next();
            }
            SetNextItemWidth(-1);
            InputText("##action", &a.target);
            edit("Pre-delay ms", a.delay, 0, rsr::MilesBankProfile::delay_ms_max, "%.2f", 1);
            RSR_TUT_TARGET("reaudition.sound.inspector.pre_delay");
            edit("CodeValue", a.value, 0, 1);
        }
        if (clips.empty())
            return;
        auto &it = clips[clip];
        ui::section_title("Properties");
        if (renameFocus)
        {
            SetKeyboardFocusHere();
            renameFocus = false;
        }
        SetNextItemWidth(-1);
        InputText("##name", &it.name);
        auto field = [&](const char *label, float Clip::*member, float lo, float hi) {
            if (edit(label, it.*member, lo, hi) && lanes)
                for (auto &other : clips)
                    if (other.chosen)
                    {
                        other.*member = it.*member;
                        other.end = std::max(other.start + .001f, other.end);
                    }
        };
        field("Start s", &Clip::start, 0, std::max(0.f, it.end - .001f));
        field("End s", &Clip::end, it.start + .001f, 60);
        field("Fade in s", &Clip::fadeIn, 0, 2);
        field("Fade out s", &Clip::fadeOut, 0, 2);
        field("Volume dB", &Clip::gain, gainFloorDb, gainCeilDb);
        RSR_TUT_TARGET("reaudition.sound.inspector.volume");
        field("Pitch st", &Clip::pitch, -24, 24);
        RSR_TUT_TARGET("reaudition.sound.inspector.pitch");
        field("Pitch random", &Clip::random, 0, 12);
        RSR_TUT_TARGET("reaudition.sound.inspector.pitch_random");
        field("Pre-delay s", &Clip::delay, 0, 60);
        field("Loop overlap", &Clip::overlap, 0, 1);
        field("Stretch", &Clip::stretch, .1f, 4);
        field("Weight", &Clip::weight, 0, 100);
        if (pick("Linear", it.shape == 0))
            it.shape = 0;
        next();
        if (pick("Fast", it.shape == 1))
            it.shape = 1;
        next();
        if (pick("Slow", it.shape == 2))
            it.shape = 2;
        InputInt("Repeat", &it.loops);
        RSR_TUT_TARGET("reaudition.sound.inspector.repeat");
        toggle("Infinite", infinite);
        TextWrapped("Start %.0f ms   End %.0f ms", it.start * 1000, it.end * 1000);
        TextWrapped("Fade in %.0f ms   Fade out %.0f ms", it.fadeIn * 1000, it.fadeOut * 1000);
        TextWrapped("Pitch %.1f st   Random pitch %.1f st", it.pitch, it.random);
        TextDisabled("Pre-delay %.0f ms", it.delay * 1000);
        TextDisabled("Loop overlap %.0f ms", it.overlap * 1000);
        ui::section_title("Takes");
        for (auto label : {"Random", "Sequence", "Switch"})
        {
            if (pick(label, mode == label[1]))
                mode = label[1];
            RSR_TUT_CONTROL_N("reaudition.sound.inspector.takes.", label);
            if (label[0] == 'R')
                next();
        }
        toggle("Shuffle", shuffle);
        InputInt("Avoid last", &avoid);
        InputText("Voice class", &voice);
        ui::section_title("Positioning");
        toggle("3D emitter", emitter);
        edit("Distance", distance, 0, 1000);
        ui::section_title("Conversion");
        toggle("Normalize", normalize);
        InputText("Format", &formatName);
        toggle("Transitions", transitions);
        if (transitions)
        {
            InputText("Next event", &transitionTo);
            edit("Crossfade ms", crossfade, 0, 5000);
        }
        toggle("Advanced", advanced);
        if (advanced)
        {
            edit("High-pass Hz", it.highpass, 0, 24000);
            edit("Slip s", it.slip, -60, 60);
        }
    }
    if (buses.empty())
        return;
    if (!mix && tab == 3 && !fx.empty() && !CollapsingHeader("Routing and master"))
        return;
    ui::section_title("Routing");
    InputText("Output", &output);
    InputText("Send", &c.target);
    edit("Send gain", c.send, gainFloorDb, gainCeilDb);
    edit("Route gain", c.route, gainFloorDb, gainCeilDb);
    edit("Path gain", c.current().gain, gainFloorDb, gainCeilDb);
    auto &[key, v] = levels()[busIndex];
    if (edit("Bus gain", v, gainFloorDb, key.empty() ? 0.f : gainCeilDb))
        sendMix();
    if (pick("Game parameters"))
    {
        tab = 3;
        mix = false;
        curves = true;
        sheet = false;
    }
    if (!mix)
    {
        ui::section_title("Master");
        meters();
    }
}
void pausePlayback()
{
    paused = !paused;
    if (localPreview() && !monitoring && !paused && readyKey == previewKey())
        startPreview(cursor);
    else if (device.handle)
        device.pause(paused);
    else if (!events.empty())
        service().send(paused ? "pause" : "resume");
}
#include "reaudition_flow.inl"
void workspace()
{
    using namespace ImGui;
    pollBank();
    pollWave();
    pollEventLink();
    if (milesEvents() && busy.empty() && flowPending < 0 && selected >= 0 && selected < int(events.size()) &&
        flowRequested.insert(selected).second)
    {
        flowPending = selected;
        service().send("flow", {{"event", events[selected]}});
    }
    PushStyleColor(ImGuiCol_CheckMark, gold);
    ui::kit_begin_frame();
    {
        ui::MetricsScope scope;
        auto &m = scope.values();
        m.space_m = 5;
        m.space_s = 6;
        m.icon_button = 26;
        m.control_h = std::max(28.f, std::ceil(GetFontSize() * 1.25f) + 4 * m.scale); // the text with its tails
        m.row_h = 32;
        const auto &t = ui::tok();
        PushStyleVar(ImGuiStyleVar_FramePadding, {5, 3});
        PushStyleVar(ImGuiStyleVar_ItemSpacing, {5, 3});
        PushStyleVar(ImGuiStyleVar_WindowPadding, {7, 4});
        PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
        PushStyleVar(ImGuiStyleVar_ChildBorderSize, 1);
        PushStyleColor(ImGuiCol_ChildBg, IM_COL32(17, 17, 19, 255));
        PushStyleColor(ImGuiCol_Text, ink);
        PushStyleColor(ImGuiCol_TextDisabled, muted);
        PushStyleColor(ImGuiCol_Border, grid);
        PushStyleColor(ImGuiCol_FrameBg, dark);
        PushStyleColor(ImGuiCol_SliderGrab, accent());
        PushStyleColor(ImGuiCol_PlotLines, gold);
        PushStyleColor(ImGuiCol_Header, tint(accent(), .2f));
        PushStyleColor(ImGuiCol_PlotHistogram, gold);
        auto &io = GetIO();
        updatePreview();
        if (running && !paused && !localPreview())
            cursor += io.DeltaTime;
        if (busIndex < 0 || busIndex >= int(levels().size()))
            busIndex = 0;
        tutorialMix();
        history[tick] = peak;
        tick = (tick + 1) % 160;
        // Miles event playback runs in the service; advance the transport clock by elapsed time.
        if (running && monitoring && !paused && !device.handle)
            cursor += io.DeltaTime;
        if (!io.WantTextInput && !commands)
        {
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_S))
                saveStudio();
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_B))
            {
                drawer = Drawer::Banks;
                task("export");
            }
            // Registry action claims the chord, so the app palette (also on Space) yields to playback.
            if (rsr::keys::pressed("audio.play_pause"))
            {
                if (running)
                    stop();
                else
                    play();
            }
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_Tab))
                mix = !mix;
            if (IsKeyPressed(ImGuiKey_I))
                markIn = std::min(cursor, markOut);
            if (IsKeyPressed(ImGuiKey_O))
                markOut = std::max(cursor, markIn);
            if (!io.KeyCtrl && IsKeyPressed(ImGuiKey_S))
                split(cursor);
            if (!clips.empty() && IsKeyPressed(ImGuiKey_R))
                clips[clip].reverse = !clips[clip].reverse;
            if (!io.KeyCtrl && IsKeyPressed(ImGuiKey_F))
                zoom = 1;
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_A))
                for (auto &v : clips)
                    v.chosen = true;
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_Z))
                restore();
            if (rsr::keys::pressed("audio.commands")) // claimed, so the app palette yields
                commands = !commands;
            if (IsKeyPressed(ImGuiKey_F2))
            {
                tab = 1;
                mix = false;
                renameFocus = true;
            }
            if (io.KeyCtrl && IsKeyPressed(ImGuiKey_1))
            {
                mix = false;
                tab = 0;
            }
            if (IsKeyPressed(ImGuiKey_Delete) && tab == 2 && !mix)
            {
                auto &a = eventActions();
                if (a.size() > 1 && actionIndex >= 0 && actionIndex < int(a.size()) && !a[actionIndex].fromBank)
                {
                    a.erase(a.begin() + actionIndex);
                    selectFlow(FlowPart::Action);
                    actionIndex = 0;
                }
            }
        }
        if (IsKeyPressed(ImGuiKey_Escape))
        {
            commands = sheet = false;
            drawer = Drawer::Closed;
            if (IsMouseDown(0) && !undo.empty())
            {
                clips = undo;
                clip = 0;
            }
        }
        float width = GetContentRegionAvail().x;
        auto origin = GetCursorScreenPos();
        float l = std::clamp(width * .19f, 250.f, 302.f), r = std::clamp(width * .166f, 252.f, 340.f);
        bool laneWorkspace =
            !mix && (tab == 4 || (tab == 0 && lanes && eventEditor && !eventPreview && !clips.empty()));
        if (laneWorkspace)
            l = std::clamp(width - 1214.f, 260.f, 300.f);
        bool fullSheet = !mix && tab == 3 && sheet && !buses.empty();
        bool standalone = fullSheet && !sheetTools && !commands && notice.empty() && drawer == Drawer::Closed;
        bool showTree = (!mix && !fullSheet) || (mix && mixTree);
        bool showDetails = (mix ? mixDetails : studioDetails) && !fullSheet;
        const bool eqLayout = eqSelected() && width >= 1440;
        wideEq = eqLayout;
        if (eqLayout)
        {
            l = std::floor(width * .162f);
            r = std::floor(width * .205f);
        }
        const bool routing = flowPage();
        if (routing)
            l = std::min(300.f, width * .27f);
        // The host ribbon supplies the module navigation.
        float panelGap = eqLayout ? 1.f : 5.f;
        // Each layout keeps its own column widths.
        const char *treePane = nullptr, *detailsPane = nullptr;
        if (showTree)
            treePane = laneWorkspace ? "reaudition.lanes.tree"
                       : eqLayout    ? "reaudition.eq.tree"
                       : routing     ? "reaudition.flow.tree"
                       : mix         ? "reaudition.mix.tree"
                                     : "reaudition.tree";
        if (showDetails)
            detailsPane = eqLayout ? "reaudition.eq.details" : mix ? "reaudition.mix.details" : "reaudition.details";
        // The browser is never narrower than the names of its tabs.
        float tabNames = 2 * GetStyle().WindowPadding.x + GetStyle().ScrollbarSize;
        for (const char *name : {"Audio", "Events", "Buses", "Library"})
            tabNames += CalcTextSize(name).x + 2 * ui::met().space_xs;
        const float listLeast = std::max(ui::pane_list_least(), tabNames), formLeast = ui::pane_form_least();
        {
            const auto sides = ui::pane_fit(GetContentRegionAvail(), {treePane, l, listLeast},
                                            {detailsPane, r, formLeast}, formLeast, panelGap);
            if (showTree)
                l = sides.first;
            if (showDetails)
                r = sides.second;
        }
        float split = routing ? 1.f : panelGap;
        bool rail = laneWorkspace && !showDetails && width > 1210;
        const float treeGap = laneWorkspace ? 1.f : split;
        float offset = showTree && width > 1210 ? l + treeGap : 0;
        const float railWidth = rail ? ui::pane_extent("reaudition.lanes.rail", std::clamp(width - offset - 1175, 38.f, 416.f),
                                                       38.f, width - offset - 2 * formLeast)
                                     : 0.f;
        const float railGap = rail ? railWidth + 1 : 0.f;
        if (laneWorkspace && offset)
        {
            auto d = GetWindowDrawList();
            d->AddRectFilled(origin, {origin.x + width, origin.y + GetContentRegionAvail().y}, grid);
        }
        bool transport = expandedTransport || !busy.empty();
        const bool flowSummary = routing && !matrix && !showDetails && !clips.empty() && width - offset >= 1400;
        // The icon strip, with the property summary beside it when there is room.
        const float strip = 38.f;
        float propertyStrip = routing && !showDetails ? strip : 0.f;
        if (flowSummary)
            propertyStrip += ui::pane_extent("reaudition.flow.summary", 360.f, listLeast,
                                             width - offset - strip - 2 * formLeast);
        bool fullHeightStrip = offset && propertyStrip && !commands && notice.empty();
        if (fullHeightStrip && !matrix && !flowSummary)
        {
            float preferred = offset + (studioConsole ? 1173 : 1153) + propertyStrip;
            float extra = std::clamp(width - preferred, 0.f, 80.f);
            // Keep the browser stationary when moving between the 2 layouts.
            origin.x += std::min(extra, 50.f);
            width -= extra;
        }
        if (!standalone)
        {
            SetCursorScreenPos({origin.x + offset, origin.y});
            PushStyleColor(ImGuiCol_ChildBg, IM_COL32(21, 21, 23, 255));
            if (eqLayout)
                PushStyleVar(ImGuiStyleVar_WindowPadding, {6, 0});
            BeginChild("toolbar",
                       {eqLayout && showDetails ? -(r + panelGap)
                        : fullHeightStrip       ? width - offset - propertyStrip
                        : rail                  ? -railGap
                                                : 0.f,
                        eqLayout                   ? 24.f
                        : routing || laneWorkspace ? 34.f
                                                   : 36.f},
                       ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar);
            PopStyleColor();
            auto bar = GetWindowPos();
            const float control = m.control_h;
            m.control_h = 28; // the bar has a fixed height
            if (eqLayout)
            {
                PopStyleVar();
                PushStyleVar(ImGuiStyleVar_ItemSpacing, {2, 3});
                m.icon_button = 22;
                m.control_h = 22;
                auto a = GetCursorScreenPos();
                float span = CalcTextSize("ReAudition").x + 36;
                GetWindowDrawList()->AddRectFilled({a.x - 3, a.y - 2}, {a.x + span, a.y + 25}, tint(gold, .15f), 4);
            }
            if (routing)
                GetWindowDrawList()->AddRectFilled(bar, {bar.x + GetWindowWidth(), bar.y + 2}, gold);
            else
                GetWindowDrawList()->AddLine(bar, {bar.x + GetWindowWidth(), bar.y}, accent(), 2);
            if (routing)
            {
                if (flowDropdown("flow tools", "ReAudition", 124, Icon::Wave))
                    OpenPopup("signal tools");
                SetNextWindowSize({std::min(io.DisplaySize.x, 460.f), 0});
                if (BeginPopup("signal tools"))
                {
                    MenuItem("Inspector", nullptr, &studioDetails);
                    MenuItem("Transport and status", nullptr, &expandedTransport);
                    if (MenuItem("Find commands"))
                        commands = true;
                    Separator();
                    flowTools();
                    EndPopup();
                }
            }
            else if (laneWorkspace)
                laneTitle();
            else
            {
                if (eqLayout)
                {
                    eqIcon(Icon::Wave, {bar.x + 14, bar.y + 12}, gold);
                    Dummy({16, 22});
                }
                else
                    ui::icon(Icon::Wave, accent(), 21);
                next();
                ui::push_font_semibold();
                AlignTextToFramePadding();
                TextUnformatted("ReAudition");
                ui::pop_font();
                if (eqLayout)
                {
                    next();
                    auto p = GetCursorScreenPos();
                    if (InvisibleButton("Module commands", {15, 24}))
                        commands = !commands;
                    ui::draw_icon(GetWindowDrawList(), Icon::ChevronDown, {p.x + 7, p.y + 12}, 12, gold);
                    SetItemTooltip("Module commands");
                }
            }
            next();
            auto anchor = GetCursorScreenPos();
            if (laneWorkspace ? laneMenuButton("Project", drawer == Drawer::Project)
                              : pick("Project", drawer == Drawer::Project, 0, Icon::None, eqLayout ? 24.f : 27.f))
                drawer = drawer == Drawer::Project ? Drawer::Closed : Drawer::Project;
            RSR_TUT_TARGET("reaudition.mix.project");
            RSR_TUT_CONTROL("reaudition.sound.top.project");
            if (captureDrawers)
                projectButton = {GetItemRectMin().x + GetItemRectSize().x * .5f, GetItemRectMin().y + 13};
            next();
            if (laneWorkspace ? laneMenuButton("Banks", drawer == Drawer::Banks)
                              : pick("Banks", drawer == Drawer::Banks, 0, Icon::None, eqLayout ? 24.f : 27.f))
                drawer = drawer == Drawer::Banks ? Drawer::Closed : Drawer::Banks;
            RSR_TUT_CONTROL("reaudition.sound.top.banks");
            if (captureDrawers)
                banksButton = {GetItemRectMin().x + GetItemRectSize().x * .5f, GetItemRectMin().y + 13};
            auto toggleEnd = GetItemRectMax();
            next();
            int pageMode = mix;
            const char *modes[] = {"Studio", "Mix"};
            if (routing)
                flowMenu();
            else if (eqLayout)
            {
                SetCursorPosY(GetCursorPosY() + 3);
                eqChoice("Studio", true);
                next();
                if (eqChoice("Mix", false))
                    mix = true;
            }
            else if (ui::segmented("mode", &pageMode, modes, 2))
                mix = pageMode != 0;
            next();
            if (eqLayout)
                SetCursorPosY(0);
            if (laneWorkspace && tab == 0 && studioConsole)
            {
                auto pos = GetCursorScreenPos();
                if (InvisibleButton("Layout preset", {26, 26}))
                    OpenPopup("layout menu");
                for (int i = 0; i < 4; ++i)
                {
                    float x = pos.x + 7 + (i % 2) * 7.f, y = pos.y + 7 + (i / 2) * 7.f;
                    GetWindowDrawList()->AddRect({x, y}, {x + 5, y + 5}, muted, 1);
                }
                SetItemTooltip("Layout preset");
                laneMenu("layout menu");
                next();
            }
            const char *profileLabel = profile.empty() ? "Profile" : profile.c_str();
            if (routing         ? flowDropdown("profile", profile.empty() ? "Profile" : profile, 82)
                : laneWorkspace ? laneDropdown(profileLabel, 96)
                : eqLayout      ? eqMenu("profile", profileLabel, 76)
                                : pick(profileLabel, false, 96, Icon::ChevronDown))
            {
                drawer = Drawer::Project;
                profileEdit = true;
            }
            if (eqLayout)
                eqHeaderExtras();
            const bool flowBar = routing && GetWindowWidth() > 1120;
            if (!eqLayout)
                ui::push_font_mono();
            float clockWidth = flowBar ? CalcTextSize("00:00.000").x : CalcTextSize("00:00.000 / 00:00.000").x + 12;
            if (!eqLayout)
                ui::pop_font();
            if (flowBar)
                clockWidth += CalcTextSize("/ 00:00.000").x + 5;
            float reserved =
                clockWidth + CalcTextSize("Generate bank").x + 121 + (pinPlay ? 31 : 0) + (!mix && !fullSheet ? 31 : 0);
            if (laneWorkspace)
                reserved =
                    clockWidth + CalcTextSize("Generate bank").x + 66 + (pinPlay ? 31 : 0) + (showDetails ? 31 : 0);
            float gap = GetContentRegionAvail().x - reserved + (eqLayout ? 78 : 0);
            // Keep the transport clear of the profile at larger UI kit sizes
            // and when a pinned event adds another control to the row.
            float transportStart = GetItemRectMax().x - bar.x + 5;
            float transportTools = (pinPlay ? 124.f : 93.f) + clockWidth + 5 + CalcTextSize("Generate bank").x + 36 + 6;
            const float metersWidth = 133 + 31;
            bool flowLevels = flowBar && transportStart + transportTools + metersWidth <= GetWindowWidth();
            bool showTransport = flowBar ? transportStart + transportTools <= GetWindowWidth() : gap > 100;
            // `gap` is measured from the start of the line; the items before the transport take their part of it.
            const auto transportAt = [&] {
                return GetWindowWidth() - (eqLayout ? clockWidth + CalcTextSize("Generate bank").x + 117 + (pinPlay ? 25 : 0)
                                                    : reserved + (laneWorkspace ? 93.f : gap > 166 ? 162.f : 98.f));
            };
            if (!flowBar && transportAt() < transportStart)
                gap = std::min(gap, 166.f);
            if (!flowBar && transportAt() < transportStart)
            {
                showTransport = false;
                gap = 0;
            }
            transport = transport || !showTransport;
            bool fullLaneBar = laneWorkspace && gap > 100 && !pinPlay && !showDetails;
            if (showTransport && !fullLaneBar)
            {
                if (flowBar)
                    SameLine(GetWindowWidth() - transportTools - (flowLevels ? metersWidth : 0));
                else if (eqLayout)
                {
                    SameLine(std::max(GetItemRectMax().x - bar.x + 5, transportAt()));
                }
                else
                    SameLine(transportAt());
                auto transportButton = [&](const char *id, Icon icon, const char *hint, bool on = false) {
                    return routing ? flowTool(id, icon, hint, on) : ui::icon_button(id, icon, hint, on);
                };
                if (transportButton("halt", Icon::Stop, "Stop"))
                    stop();
                next();
                bool playing = (running && !paused) || (eqLayout && !eqDemo.empty() && !captureLevels.empty());
                if (transportButton("audition", playing ? Icon::Pause : Icon::Play, "Play or pause",
                                    (routing || eqLayout) && playing))
                {
                    if (running)
                        pausePlayback();
                    else
                        play();
                }
                RSR_TUT_TARGET("reaudition.mix.play");
                next();
                if (eqLayout ? eqLoopButton(loop) : transportButton("repeat", Icon::Refresh, "Loop", loop))
                    loop = !loop;
            }
            if (gap > 100 && !eqLayout && !flowBar && !laneWorkspace)
            {
                next();
                if (ui::icon_button("transport panel", Icon::ChevronDown, "Transport and status", expandedTransport))
                    expandedTransport = !expandedTransport;
            }
            if (pinPlay)
            {
                next();
                if (ui::icon_button("pinned", Icon::Play, "Play event"))
                    play();
            }
            if ((flowBar ? showTransport : gap > 0) && !fullLaneBar)
            {
                next();
                if (eqLayout)
                    ui::push_font_semibold();
                else
                    ui::push_font_mono();
                AlignTextToFramePadding();
                const auto clockPos = GetCursorScreenPos();
                TextColored(ColorConvertU32ToFloat4(lightGold), "%02d:%06.3f", int(cursor / 60),
                            std::fmod(cursor, 60.f));
                if (eqLayout)
                    ui::pop_font();
                next();
                if (flowBar)
                {
                    ui::pop_font();
                    TextColored(ColorConvertU32ToFloat4(flowFaint), "/ %02d:%06.3f", int(duration / 60),
                                std::fmod(duration, 60.f));
                }
                else
                {
                    TextDisabled("/ %02d:%06.3f", int(duration / 60), std::fmod(duration, 60.f));
                    if (!eqLayout)
                        ui::pop_font();
                }
                RSR_TUT_TARGET_RECT("reaudition.sound.top.time", clockPos, GetItemRectMax());
            }
            if (flowLevels)
            {
                next();
                auto levelPos = GetCursorScreenPos();
                for (int ch = 0; ch < 2; ++ch)
                    flowGain({levelPos.x, levelPos.y + 6 + ch * 9}, 90,
                             flowExample ? flowTransportLevels[ch] : meterLevel("", ch), 6);
                ui::push_font_small();
                labelAt({levelPos.x + 95, levelPos.y}, 45, 26, flowDb(peak), muted);
                ui::pop_font();
                Dummy({128, 26});
                next();
                if (flowTool("validate", Icon::Check, "Validate bank"))
                    task("validate");
            }
            else if (!flowBar && !eqLayout && !laneWorkspace && gap > 166)
            {
                next();
                auto levelPos = GetCursorScreenPos();
                for (int ch = 0; ch < 2; ++ch)
                {
                    float y = levelPos.y + 7 + ch * 8;
                    float v = std::clamp(meterLevel("", ch), 0.f, 1.f);
                    auto d = GetWindowDrawList();
                    d->AddRectFilled({levelPos.x, y}, {levelPos.x + 58, y + 5}, trackColor);
                    d->AddRectFilledMultiColor({levelPos.x, y}, {levelPos.x + 58 * v, y + 5}, bronze, lightGold,
                                               lightGold, bronze);
                }
                Dummy({58, 26});
            }
            if (fullLaneBar)
                laneTransport();
            else if (eqLayout)
                SameLine(GetWindowWidth() - CalcTextSize("Generate bank").x - 35);
            else
                next();
            bool generate = eqLayout ? eqBankButton() : routing ? flowBankButton() : bankButton();
            RSR_TUT_TARGET("reaudition.sound.top.generate");
            if (generate)
            {
                drawer = Drawer::Banks;
                task("export");
            }
            if (!eqLayout && !flowBar && !laneWorkspace)
            {
                next();
                if (ui::icon_button("find", Icon::Search, "Find commands", commands))
                    commands = !commands;
                RSR_TUT_CONTROL("reaudition.sound.top.find");
            }
            if (!eqLayout && !mix && !fullSheet && !flowBar && (!laneWorkspace || showDetails))
            {
                next();
                if (ui::icon_button("inspector", Icon::Sliders, "Inspector", studioDetails))
                    studioDetails = !studioDetails;
                RSR_TUT_CONTROL("reaudition.sound.top.inspector");
            }
            if (eqLayout)
            {
                PopStyleVar();
                m.icon_button = 26;
            }
            m.control_h = control;
            EndChild();
            if (eqLayout)
                SetCursorPosY(GetCursorPosY() - 3);
            if (laneWorkspace)
                SetCursorScreenPos({origin.x, origin.y + 34});
            if (drawer != Drawer::Closed)
            {
                float panelWidth = std::min(width, 810.f);
                const char *drawerName = drawer == Drawer::Project ? "##reaudition-project" : "##reaudition-banks";
                if (const auto *shown = FindWindowByName(drawerName))
                    panelWidth = shown->Size.x;
                SetNextWindowPos({std::max(origin.x, std::min(anchor.x, origin.x + width - panelWidth)), toggleEnd.y + 6});
                SetNextWindowSize({panelWidth, 0}, ImGuiCond_FirstUseEver);
                SetNextWindowSizeConstraints({std::min(width, listLeast), 0},
                                             {width, std::max(100.f, GetContentRegionAvail().y)});
                if (Begin(drawerName, nullptr,
                          ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking))
                {
                    BringWindowToDisplayFront(GetCurrentWindow());
                    ui::push_font_semibold();
                    TextUnformatted(drawer == Drawer::Project ? "Project" : "Banks");
                    ui::pop_font();
                    SameLine(GetWindowWidth() - 80);
                    bool close = pick("Close");
                    projects();
                    if (close || (IsMouseClicked(0) && !rsr::ui::tutorial::pointer_on_pane() &&
                                  !IsWindowHovered(ImGuiHoveredFlags_ChildWindows) && !generate &&
                                  !IsMouseHoveringRect(anchor, toggleEnd, false) &&
                                  !IsMouseHoveringRect(bar, {origin.x + width, bar.y + 42}, false)))
                        drawer = Drawer::Closed;
                }
                End();
            }
            if (commands || !notice.empty())
            {
                SetCursorPosX(GetCursorPosX() + offset);
                BeginChild("commands and notices", {0, 75}, ImGuiChildFlags_Borders);
                if (commands)
                {
                    SetNextItemWidth(145);
                    bool run =
                        InputTextWithHint("##command", "Find command", &query, ImGuiInputTextFlags_EnterReturnsTrue);
                    next();
                    toggle("Pin play", pinPlay);
                    if (io.KeyAlt && IsKeyPressed(ImGuiKey_Enter))
                    {
                        pinPlay = !pinPlay;
                        run = false;
                    }
                    for (auto label : {"Play", "Stop", "Validate", "Batch", "Library", "Project"})
                    {
                        if (!matches(label, query))
                            continue;
                        next();
                        if (pick(label) || run)
                        {
                            run = false;
                            String cmd = label;
                            if (cmd == "Play")
                                play();
                            if (cmd == "Stop")
                                stop();
                            if (cmd == "Validate")
                                task("validate");
                            if (cmd == "Batch")
                            {
                                tab = 4;
                                mix = false;
                            }
                            if (cmd == "Library")
                            {
                                left = 3;
                                mixTree = true;
                            }
                            if (cmd == "Project")
                                drawer = Drawer::Project;
                            commands = false;
                        }
                    }
                }
                if (!notice.empty())
                {
                    if (pick("Dismiss"))
                        notice.clear();
                    next();
                    TextWrapped("%s", notice.c_str());
                }
                EndChild();
            }
        }
        if (fullHeightStrip && !commands && notice.empty())
            SetCursorScreenPos({origin.x, origin.y + 34});
        float h = std::max(80.f, GetContentRegionAvail().y - (transport && !standalone ? 32 : 0));
        if (eqLayout)
        {
            h -= 21;
            eqHints({origin.x, GetCursorScreenPos().y + h}, width);
            auto d = GetWindowDrawList();
            if (showTree)
                d->AddRectFilled({origin.x + l, origin.y}, {origin.x + l + panelGap, GetCursorScreenPos().y + h}, grid);
            if (showDetails)
                d->AddRectFilled({origin.x + width - r - panelGap, origin.y},
                                 {origin.x + width - r, GetCursorScreenPos().y + h}, grid);
        }
        {
            // Drag edges come before the panes, so they take the pointer first.
            const ImVec2 at{origin.x, GetCursorScreenPos().y}, area{width, h};
            if (showTree)
                ui::pane_edge(treePane, ui::PaneSide::Left, at, area, treeGap);
            if (showDetails)
                ui::pane_edge(detailsPane, ui::PaneSide::Right, at, area, panelGap);
            if (rail)
                ui::pane_edge("reaudition.lanes.rail", ui::PaneSide::Right, at, area, 1.f);
            if (flowSummary)
                ui::pane_edge("reaudition.flow.summary", ui::PaneSide::Right, at, area);
        }
        if (showTree)
        {
            auto editor = GetCursorScreenPos();
            if (offset)
                SetCursorScreenPos(origin);
            bool eqBuses = eqLayout && left == 2;
            bool laneTree = laneWorkspace && left == 0;
            float browserHeight = h + (offset ? editor.y - origin.y : 0);
            BeginChild("Browser", {l, browserHeight},
                       eqBuses    ? 0
                       : laneTree ? ImGuiChildFlags_AlwaysUseWindowPadding
                                  : ImGuiChildFlags_Borders,
                       routing && left == 0 ? flowScrollFlags(l, browserHeight)
                       : laneTree           ? ImGuiWindowFlags_NoScrollbar
                                            : 0);
            if (eqBuses)
                eqBusBrowser();
            else if (routing && left == 0)
                flowBrowser();
            else if (laneTree)
                laneBrowser();
            else
                browser();
            EndChild();
            SetCursorScreenPos({origin.x + l + treeGap, editor.y});
        }
        dropTime = -1;
        float editorWidth =
            width - (showTree ? l + treeGap : 0) - (showDetails ? r + panelGap : railGap) - propertyStrip;
        BeginChild("Editor", {std::max(100.f, editorWidth), h},
                   routing || eqLayout || laneWorkspace ? ImGuiChildFlags_None : ImGuiChildFlags_Borders,
                   routing && !matrix ? flowScrollFlags(editorWidth, h)
                   : laneWorkspace    ? ImGuiWindowFlags_NoScrollbar
                                      : 0);
        if (clips.empty() && events.empty())
        {
            ui::section_title("ReAudition");
            TextWrapped("Drop a Miles project, bank or WAV here, or choose one");
            if (pick("Open file", false, 0, Icon::Folder) && busy.empty())
                openPicked();
            ui::section_title("Banks", int(foundBanks.size()));
            bankRows();
        }
        else if (standalone)
            rack();
        else if (mix && !buses.empty())
            mixer();
        else if (mix)
            TextDisabled("No buses. Open a Miles project or bank to see them.");
        else if (routing)
            flowEditor();
        else
        {
            bool eventLanes = tab == 0 && lanes && eventEditor && !eventPreview && !clips.empty();
            float available = GetContentRegionAvail().x;
            bool inlineTools = false;
            if (laneWorkspace)
            {
                laneTabs(available);
                eventLanes = tab == 0 && lanes && eventEditor && !eventPreview && !clips.empty();
            }
            else
            {
                const auto &tabs = viewTabs;
                const Icon icons[] = {Icon::Play, Icon::Wave, Icon::Graph, Icon::Sliders, Icon::List};
                for (int i = 0; i < 5; ++i)
                {
                    if (eqLayout && i == 4 && !io.KeyAlt &&
                        !IsMouseHoveringRect(GetWindowPos(), {GetWindowPos().x + available, GetWindowPos().y + 24}))
                        break;
                    if (i)
                        next();
                    if (eqLayout ? eqTab(tabs[i], i == 2 ? Icon::Link : icons[i], tab == i)
                                 : pick(tabs[i], tab == i, 0, available > 680 ? icons[i] : Icon::None))
                        tab = i;
                    RSR_TUT_CONTROL_N("reaudition.sound.centre.tab.", tabs[i]);
                    if (i == 2)
                        RSR_TUT_CONTROL("reaudition.mix.tab_flow");
                    if (i == 3)
                        RSR_TUT_CONTROL("reaudition.mix.tab_dsp");
                    if (tab == i)
                    {
                        auto a = GetItemRectMin(), b = GetItemRectMax();
                        GetWindowDrawList()->AddLine({a.x, b.y}, b, accent(), 2);
                    }
                }
                if (tab < 3 && !buses.empty() && available > 795)
                {
                    next();
                    toggle("Mixer", studioConsole);
                    RSR_TUT_TARGET("reaudition.mix.mixer_toggle");
                    if (tab == 0 && !clips.empty() && !eventPreview)
                    {
                        next();
                        toggle("Edit clips", eventEditor);
                    }
                }
                if (tab == 3 && !buses.empty() && available > 865)
                {
                    SameLine(available - (eqLayout ? 224 : 300));
                    auto &name = levels()[busIndex].first;
                    String busLabel = "Bus " + (name.empty() ? String("Master") : name);
                    if (eqLayout ? eqMenu("bus", busLabel, 116, true)
                                 : pick(busLabel.c_str(), false, 160, Icon::Sliders))
                        OpenPopup("bus list");
                    if (BeginPopup("bus list"))
                    {
                        for (int i = 0; i < int(buses.size()); ++i)
                            if (Selectable(buses[i].first.empty() ? "Master" : buses[i].first.c_str(), i == busIndex))
                                busIndex = i;
                        EndPopup();
                    }
                }
                eventLanes = tab == 0 && lanes && eventEditor && !eventPreview && !clips.empty();
                inlineTools = !eventLanes && (tab == 0 || tab == 2) && available > 1140;
                if (inlineTools)
                {
                    next();
                    flowTools();
                }
                if (eventLanes || (tab == 1 && lanes))
                {
                    next();
                    if (pick("Edit", false, 0, Icon::Sliders))
                        OpenPopup("clip tools");
                    RSR_TUT_CONTROL("reaudition.sound.centre.edit");
                    SetNextWindowSize({std::min(605.f, available), 0});
                    if (BeginPopup("clip tools"))
                    {
                        clipTools();
                        EndPopup();
                    }
                    if (!studioConsole && available > 1140)
                    {
                        next();
                        toggle("Snap grid", snap);
                        next();
                        toggle("Zero crossings", zero);
                        next();
                        toggle("Ripple", ripple);
                    }
                    if (!events.empty() && available > 1000)
                    {
                        next();
                        float roomForTitle = GetContentRegionAvail().x - 146;
                        if (roomForTitle > 0)
                        {
                            labelAt(GetCursorScreenPos(), roomForTitle, 27, events[selected], muted, 1);
                            Dummy({roomForTitle, 27});
                        }
                    }
                }
                if (tab == 4 && available > 945)
                {
                    SameLine(available - 510);
                    batchControls();
                }
                next();
                float modeWidth = eqLayout ? 105.f : 134.f;
                if (GetContentRegionAvail().x > modeWidth)
                    SetCursorPosX(GetCursorPosX() + GetContentRegionAvail().x - modeWidth);
                if (eqLayout)
                    SetCursorPosY(GetCursorPosY() + 3);
                if (tab == 1 && pick("Single", !lanes))
                    lanes = false;
                if (tab != 1 && (eqLayout ? eqChoice("Rack", !lanes && tab == 3) : pick("Rack", !lanes && tab == 3)))
                {
                    lanes = false;
                    tab = 3;
                }
                next();
                if (eqLayout ? eqChoice("Lanes", lanes) : pick("Lanes", lanes))
                {
                    lanes = true;
                    if (tab > 1 && tab != 3)
                        tab = 1;
                }
                RSR_TUT_TARGET("reaudition.mix.lanes");
                RSR_TUT_CONTROL("reaudition.sound.centre.lanes");
                if (eqLayout)
                    SetCursorPosY(23);
                else
                    Separator();
            }
            if (tab == 3 && buses.empty())
                TextDisabled("No buses. Open a Miles project or bank to see them.");
            else if (eqLayout && eqSelected())
                eqEditor();
            else if (tab == 3)
                rack();
            else if (clips.empty() && (tab == 1 || tab == 4))
                TextDisabled("No sounds. Open a Miles project, bank or WAV from Project.");
            else if (tab == 4)
            {
                if (!laneWorkspace && available <= 945)
                    batchControls();
                batch();
            }
            else
            {
                bool console = studioConsole && !buses.empty();
                const ImVec2 room = GetContentRegionAvail();
                const float mixerHeight =
                    console && expandedMixer
                        ? ui::pane_edge("reaudition.console", ui::PaneSide::Bottom, GetCursorScreenPos(), room, 190.f,
                                        4 * GetFrameHeight(), room.y - 4 * GetFrameHeight())
                        : 0.f;
                if (console)
                    BeginChild("upper editor",
                               {0, laneWorkspace && !expandedMixer
                                       ? std::max(165.f, GetContentRegionAvail().y - 40)
                                       : std::max(1.f, GetContentRegionAvail().y - (expandedMixer ? mixerHeight
                                                                                      : eventLanes  ? 0
                                                                                                    : 34))},
                               ImGuiChildFlags_None, eventLanes ? ImGuiWindowFlags_NoScrollbar : 0);
                if (tab == 1 || eventLanes)
                    timeline();
                else
                    flow(inlineTools);
                if (console)
                {
                    EndChild();
                }
                if (console && laneWorkspace && !expandedMixer)
                    laneMixerShelf();
                else if (console)
                {
                    Separator();
                    PushID("console fold");
                    if (pick("Mixer", expandedMixer, 0, expandedMixer ? Icon::ChevronDown : Icon::ChevronRight))
                        expandedMixer = !expandedMixer;
                    PopID();
                    if (expandedMixer)
                        consoleStrips(GetContentRegionAvail().x, false, true);
                    else
                        for (int i = 0; i < int(buses.size()); ++i)
                        {
                            auto &name = buses[i].first;
                            next();
                            if (GetContentRegionAvail().x < 140)
                            {
                                Dummy({0, 0});
                                break;
                            }
                            PushID(i);
                            if (pick(name.empty() ? "Master" : name.c_str(), i == busIndex,
                                     std::min(120.f, CalcTextSize(name.empty() ? "Master" : name.c_str()).x + 14)))
                            {
                                busIndex = i;
                                expandedMixer = true;
                            }
                            PopID();
                            next();
                            auto p = GetCursorScreenPos();
                            Dummy({44, 26});
                            auto draw = GetWindowDrawList();
                            draw->AddRectFilled({p.x, p.y + 11}, {p.x + 44, p.y + 15}, grid, 2);
                            draw->AddRectFilled({p.x, p.y + 11},
                                                {p.x + 44 * std::clamp(meterLevel(name, 0), 0.f, 1.f), p.y + 15}, gold,
                                                2);
                        }
                }
            }
        }
        EndChild();
        if (BeginDragDropTarget())
        {
            if (auto payload = AcceptDragDropPayload("RVSOUND"))
            {
                int index = *static_cast<const int *>(payload->Data);
                if (index >= 0 && index < int(clips.size()))
                {
                    clip = index;
                    eventPreview = false;
                    if (native.decode)
                        selectBankAudio(false);
                    clips[index].chosen = true;
                    if (dropTime >= 0)
                        cursor = dropTime;
                    clips[index].delay = cursor;
                    auto &list = actions[selected];
                    actionIndex = int(list.size());
                    list.push_back({"Play", clips[index].name, cursor * 1000});
                    tab = 0;
                    mix = false;
                    lanes = true;
                }
            }
            EndDragDropTarget();
        }
        if (propertyStrip)
        {
            auto end = GetItemRectMax();
            float top = fullHeightStrip ? origin.y : end.y - h;
            SetCursorScreenPos({end.x, top});
            flowProperties(end.y - top);
            if (flowSummary)
            {
                SetCursorScreenPos({end.x + 38, top});
                BeginChild("Flow inspector summary", {propertyStrip - 38, end.y - top}, 0,
                           ImGuiWindowFlags_NoScrollbar);
                laneInspectorSummary(true);
                EndChild();
            }
        }
        if (rail)
        {
            next();
            SetCursorScreenPos({origin.x + width - railWidth, origin.y});
            laneInspectorRail(h + GetItemRectMin().y - origin.y, railWidth);
        }
        if (showDetails)
        {
            SameLine(0, panelGap);
            float inspectorHeight = h;
            if (eqLayout && !commands && notice.empty())
            {
                auto pos = GetCursorScreenPos();
                inspectorHeight += pos.y - origin.y;
                SetCursorScreenPos({pos.x, origin.y});
            }
            BeginChild("Inspector", {0, inspectorHeight}, eqLayout ? 0 : ImGuiChildFlags_Borders);
            PushItemWidth(GetContentRegionAvail().x * .48f);
            if (!buses.empty() || (!mix && (tab == 0 || tab == 2 || (tab != 3 && !clips.empty()))))
                inspect();
            RSR_TUT_TARGET_WINDOW("reaudition.sound.inspector");
            PopItemWidth();
            EndChild();
        }
        if (transport && !standalone)
        {
            if (ui::icon_button("stop", Icon::Stop, "Stop"))
                stop();
            RSR_TUT_CONTROL("reaudition.sound.transport.stop");
            next();
            if (ui::icon_button("play", Icon::Play, "Play", running && !paused))
                play();
            RSR_TUT_CONTROL("reaudition.sound.transport.play");
            next();
            if (ui::icon_button("pause", Icon::Pause, paused ? "Resume" : "Pause", paused) && running)
            {
                pausePlayback();
            }
            RSR_TUT_CONTROL("reaudition.sound.transport.pause");
            next();
            toggle("Loop", loop);
            RSR_TUT_BOOL("reaudition.sound.transport.loop", &loop);
            next();
            if (pick(range ? "In to Out" : "Full"))
                range = !range;
            RSR_TUT_CONTROL("reaudition.sound.transport.range");
            next();

            auto track = GetCursorScreenPos();
            float span = std::max(80.f, GetContentRegionAvail().x - width * .27f);
            SetNextItemWidth(span);
            PushStyleVar(ImGuiStyleVar_GrabMinSize, 1);
            PushStyleColor(ImGuiCol_SliderGrab, ImU32(0));
            PushStyleColor(ImGuiCol_SliderGrabActive, ImU32(0));
            if (SliderFloat("##transport", &cursor, 0, duration, "%.3f s") && device.handle)
                startPreview(cursor);
            RSR_TUT_TARGET("reaudition.sound.transport.seek");
            PopStyleColor(2);
            PopStyleVar();
            auto draw = GetWindowDrawList();
            if (!IsItemActive() || IsMouseDown(0))
            {
                draw->AddRectFilled(track, GetItemRectMax(), dark, 3);
                float head = track.x + span * cursor / std::max(.001f, duration);
                draw->AddLine({track.x, track.y + 13}, {track.x + span, track.y + 13}, grid, 4);
                draw->AddLine({track.x, track.y + 13}, {head, track.y + 13}, gold, 3);
                draw->AddCircleFilled({head, track.y + 13}, 5, ink);
            }
            SetItemTooltip("%.3f s", cursor);
            next();
            {
                const bool wasNormalized = auditionNormalize;
                toggle("Normalize audition", auditionNormalize);
                RSR_TUT_CONTROL("reaudition.sound.transport.normalize");
                if (wasNormalized != auditionNormalize)
                {
                    if (running && !paused && device.handle)
                        startPreview(cursor);
                    if (!events.empty())
                        service().send("normalize", {}, {}, 0, {}, {}, {{"enabled", auditionNormalize}});
                }
                next();
                SetNextItemWidth(std::max(60.f, width * .09f));
                bool levelChanged = SliderFloat("##auditionLevel", &auditionLevel, -60.f, 12.f, "%.0f dB");
                levelChanged |= RSR_TUT_FLOAT("reaudition.sound.transport.volume", &auditionLevel);
                if (levelChanged)
                {
                    if (running && !paused && device.handle)
                        startPreview(cursor);
                    if (!events.empty())
                        service().send("level", {}, {}, 0, {}, {{"db", auditionLevel}});
                }
                SetItemTooltip("Audition volume (Miles preview level)");
                next();
            }
            String state = (events.empty() ? String("Preview") : status) + "   " + (busy.empty() ? message : busy);
            labelAt(GetCursorScreenPos(), GetContentRegionAvail().x, 26, state, t.dim);
            InvisibleButton("status", {std::max(1.f, GetContentRegionAvail().x), 26});
            SetItemTooltip("%s", state.c_str());
        }
        PopStyleColor(9);
        PopStyleVar(5);
    }
    PopStyleColor();
    ui::kit_begin_frame();
}
