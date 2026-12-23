// Called only from universal_capture_page for --ui-capture ReAudition.
std::map<String, std::array<float, 2>> captureLevels;
// Additional library and metering data for the 2 routing screenshots only.
struct FlowFolder
{
    String name;
    int count;
    std::vector<int> members;
    bool open;
};
std::vector<FlowFolder> flowFolders;
std::map<int, String> flowSourceTypes, flowEventLengths;
String flowLibrary;
struct FlowBank
{
    String name, description, state;
};
std::vector<FlowBank> flowBanks;
std::map<String, std::vector<int>> flowPools;
std::map<String, String> flowPeakDb, flowMeterDb;
std::map<String, float> flowHeldLevels, flowBusLevels;
std::array<float, 2> flowTransportLevels{};
int flowEventCount = 0;
std::map<int, String> flowEventTypes;

// Render at frames 10, 16, 22 and 30 to check both toggle and switching behavior.
bool captureDrawers = false;
ImVec2 projectButton{}, banksButton{};
void captureDrawerInput(unsigned frame)
{
    if (!captureDrawers || frame < 5)
        return;
    auto &io = ImGui::GetIO();
    if (frame >= 25)
    {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        return;
    }
    auto pos = frame < 11 || frame >= 20 ? projectButton : banksButton;
    io.AddMousePosEvent(pos.x, pos.y);
    io.AddMouseButtonEvent(0, frame == 6 || frame == 12 || frame == 17 || frame == 21 || frame == 23);
}
// Real-data capture (shared env contract): RUT_CAPTURE_OPEN opens a project, bank or WAV through the
// normal open path, RUT_CAPTURE_SELECT picks the first event (else sound) containing the text through the
// browser row path, and RUT_REVERB_VIEW picks the view afterwards: ',' or '+' separated names, each "studio",
// "mix" or a main view tab (viewTabs, case and spaces ignored, a leading part is enough: "flow", "dsp").
enum class CaptureStage
{
    None,
    Open,
    Loading,
    View,
    Ready
};
CaptureStage captureStage = CaptureStage::None;
String captureSelect, captureView;
bool captureOpen(const String &view)
{
    std::wstring buffer(32768, L'\0');
    auto length = GetEnvironmentVariableW(L"RUT_CAPTURE_OPEN", buffer.data(), DWORD(buffer.size()));
    if (!length || length >= buffer.size())
        return false;
    buffer.resize(length);
    // The module opens one project, bank or WAV at a time, like a single drop.
    auto first = buffer.substr(0, buffer.find(L';'));
    if (first.empty())
        return false;
    path = rsr::path_text(fs::path(first), false);
    std::string select(1024, '\0');
    length = GetEnvironmentVariableA("RUT_CAPTURE_SELECT", select.data(), DWORD(select.size()));
    captureSelect = length && length < select.size() ? select.substr(0, length) : String();
    captureView = view;
    captureStage = CaptureStage::Open;
    return true;
}
// Called every frame from draw(); idle unless captureOpen was requested.
void captureStep()
{
    if (captureStage == CaptureStage::Open && busy.empty())
    {
        open();
        captureStage = CaptureStage::Loading;
        return;
    }
    if (captureStage == CaptureStage::View)
    {
        if (busy.empty() && !eventLinkPending())
        {
            captureApplyView();
            captureStage = CaptureStage::Ready;
        }
        return;
    }
    // Wait for the service reply and the native bank read (sidecar or standalone) to land.
    if (captureStage != CaptureStage::Loading || !busy.empty() || opening.valid() || analysis.valid())
        return;
    if (!captureSelect.empty())
    {
        auto byName = [&](auto &&count, auto &&name) {
            for (int i = 0; i < count; ++i)
                if (matches(name(i), captureSelect))
                    return i;
            return -1;
        };
        if (int i = byName(int(events.size()), [&](int n) -> const String & { return events[n]; }); i >= 0)
        {
            left = 1;
            search = captureSelect;
            pickEvent(i, false);
        }
        else if (int i = byName(int(clips.size()), [&](int n) -> const String & { return clips[n].name; }); i >= 0)
        {
            left = 0;
            search = captureSelect;
            pickSound(i, false);
        }
        else
            notice = "Capture selection not found: " + captureSelect;
    }
    captureStage = CaptureStage::View;
}
// The view switches once the selected event's flow, native read and sound link have landed, so a tab such as
// Sound or Flow shows that event's own data.
void captureApplyView()
{
    auto plain = [](std::string_view text) {
        String out;
        for (unsigned char c : text)
            if (!std::isspace(c))
                out += char(std::tolower(c));
        return out;
    };
    std::string_view rest = captureView;
    while (!rest.empty())
    {
        const auto end = rest.find_first_of(",+");
        const auto word = plain(rest.substr(0, end));
        rest = end == std::string_view::npos ? std::string_view{} : rest.substr(end + 1);
        if (word.empty())
            continue;
        if (word == "mix" || word == "studio")
        {
            mix = word == "mix";
            continue;
        }
        int found = -1;
        for (int i = 0; i < int(std::size(viewTabs)) && found < 0; ++i)
            if (plain(viewTabs[i]).starts_with(word))
                found = i;
        if (found >= 0)
            tab = found;
        else
            notice = "Capture view not found: " + word;
    }
}
// True while the capture's bank, selection decode or processed preview is still arriving.
bool captureLoading()
{
    if (captureStage == CaptureStage::None)
        return false;
    if (captureStage != CaptureStage::Ready)
        return true;
    return !busy.empty() || eventLinkPending() || requested != SIZE_MAX || (decoding.valid() && !overviewOnly) ||
           rendering.valid() || (milesEvents() && flowPending >= 0) ||
           (localPreview() && readyKey != previewKey());
}
void eqCaptureData(Channel &c)
{
    // The approved example contains 200 evenly spaced log-frequency bins.
    // Store envelope and instantaneous levels in tenths of a plot unit.
    static constexpr unsigned short levels[][2] = {
        {1176, 610},  {1310, 641},  {1320, 636},  {1438, 882},  {1503, 718},  {1418, 908},  {1467, 1073}, {1746, 925},
        {1662, 1114}, {1724, 1199}, {1992, 1120}, {1928, 1281}, {2099, 1440}, {2083, 1452}, {2205, 1603}, {2160, 1538},
        {2371, 1644}, {2520, 1699}, {2521, 1892}, {2671, 2095}, {2750, 2105}, {2692, 2253}, {2976, 2254}, {3039, 2455},
        {3074, 2398}, {3118, 2562}, {3420, 2746}, {3321, 2763}, {3388, 2687}, {3432, 2602}, {3392, 2651}, {3448, 2639},
        {3313, 2659}, {3421, 2799}, {3330, 2642}, {3459, 2822}, {3446, 2822}, {3244, 2609}, {3255, 2694}, {3277, 2725},
        {3473, 2604}, {3336, 2709}, {3386, 2835}, {3302, 2629}, {3356, 2755}, {3324, 2632}, {3315, 2750}, {3376, 2833},
        {3375, 2652}, {3458, 2601}, {3399, 2620}, {3463, 2738}, {3443, 2601}, {3477, 2617}, {3392, 2723}, {3259, 2832},
        {3439, 2700}, {3464, 2693}, {3446, 2753}, {3357, 2609}, {3392, 2734}, {3259, 2625}, {3418, 2736}, {3348, 2824},
        {3270, 2586}, {3210, 2713}, {3412, 2724}, {3444, 2601}, {3206, 2629}, {3388, 2814}, {3282, 2811}, {3211, 2579},
        {3244, 2727}, {3363, 2787}, {3386, 2596}, {3166, 2689}, {3309, 2537}, {3156, 2616}, {3326, 2691}, {3220, 2664},
        {3358, 2706}, {3378, 2522}, {3249, 2584}, {3371, 2712}, {3186, 2634}, {3120, 2593}, {3249, 2574}, {3095, 2719},
        {3131, 2605}, {3179, 2454}, {3225, 2650}, {3100, 2521}, {3063, 2541}, {3270, 2476}, {3119, 2528}, {3279, 2490},
        {3255, 2420}, {3112, 2553}, {3125, 2408}, {3132, 2577}, {3156, 2371}, {3134, 2559}, {3116, 2557}, {3123, 2467},
        {3197, 2513}, {3075, 2384}, {3046, 2502}, {3111, 2411}, {2976, 2350}, {2983, 2531}, {3149, 2375}, {3020, 2357},
        {3016, 2473}, {2866, 2335}, {2960, 2402}, {2992, 2262}, {2836, 2426}, {2979, 2263}, {2972, 2197}, {2812, 2426},
        {2948, 2206}, {2894, 2395}, {2938, 2393}, {2841, 2283}, {2920, 2116}, {2916, 2116}, {2717, 2142}, {2715, 2176},
        {2862, 2221}, {2923, 2300}, {2725, 2128}, {2765, 2059}, {2787, 2155}, {2702, 2031}, {2700, 2004}, {2672, 2112},
        {2673, 2134}, {2717, 1956}, {2626, 2042}, {2632, 2092}, {2719, 2093}, {2511, 1979}, {2637, 2095}, {2665, 1893},
        {2539, 2020}, {2500, 2019}, {2636, 2031}, {2473, 1915}, {2443, 1796}, {2492, 1767}, {2544, 1876}, {2372, 1767},
        {2413, 1869}, {2399, 1710}, {2512, 1874}, {2392, 1712}, {2483, 1640}, {2287, 1665}, {2313, 1720}, {2377, 1729},
        {2420, 1667}, {2289, 1593}, {2212, 1655}, {2167, 1757}, {2254, 1632}, {2147, 1719}, {2289, 1462}, {2278, 1694},
        {2088, 1648}, {2094, 1539}, {2212, 1514}, {2149, 1498}, {1675, 1078}, {1517, 821},  {1423, 932},  {1425, 866},
        {1515, 763},  {1338, 832},  {1315, 788},  {1290, 585},  {1247, 695},  {1199, 586},  {1286, 550},  {1039, 540},
        {952, 340},   {1146, 434},  {1079, 323},  {1055, 403},  {858, 182},   {938, 281},   {877, 201},   {636, 117},
        {714, 124},   {678, 104},   {571, 104},   {471, 104},   {347, 104},   {294, 104},   {197, 104},   {104, 104},
    };
    eqDemo.clear();
    for (auto &sample : levels)
        eqDemo.push_back({sample[0] / 5200.f, sample[1] / 5200.f});
    c.current().gain = 3;
    c.current().fx[3].params[1].value = std::pow(10.f, -6.f / 20);
}
void laneBrowserFixture()
{
    auto &data = laneExample;
    data.folder = "Weapons";
    data.count = "38";
    data.eventCount = "214";
    data.bankInfo = "38 events 41 sources 12.4 MB";
    data.status = "Valid";
    data.stockBank = "general.mbnk";
    data.stockInfo = "Stock Apex S3 3 812 events";
    bank = "my_weapons.mbnk";
    auto sourceIndex = [&](const String &name) {
        auto it = std::find_if(clips.begin(), clips.end(), [&](const Clip &v) { return v.name == name; });
        return it == clips.end() ? -1 : int(it - clips.begin());
    };
    data.sources = {{"r97_fire_core", "Random", Icon::Sequence, 2, -1, true}};
    int take = 0;
    for (auto length : {"0.82 s", "0.79 s", "0.85 s", "0.80 s"})
    {
        auto name = "r97_fire_core_0" + std::to_string(++take);
        data.sources.push_back({name, length, Icon::Wave, 3, sourceIndex(name)});
    }
    data.sources.insert(data.sources.end(),
                        {{"r97_reload", "Sequence", Icon::List, 2, sourceIndex("r97_reload"), true},
                         {"r97_mech_surface", "Switch", Icon::Graph, 2, sourceIndex("r97_mech_surface"), true},
                         {"r97_fire_tail_int", "1.87 s", Icon::Wave, 2, sourceIndex("r97_fire_tail_int")},
                         {"r97_fire_tail_ext", "2.40 s", Icon::Wave, 2, sourceIndex("r97_fire_tail_ext")},
                         {"Footsteps", "124", Icon::Folder, 1, -1, true},
                         {"Music", "12", Icon::Folder, 1, -1, true},
                         {"Voice", "310", Icon::Folder, 1, -1, true},
                         {"UI", "46", Icon::Folder, 1, -1, true}});
    data.eventRows = {
        {"wpn_r97_fire", "3 actions", Icon::Play, 1, 0},   {"wpn_r97_fire_tail", "2 actions", Icon::Play, 1, 1},
        {"wpn_r97_reload", "4 actions", Icon::Play, 1, 2}, {"wpn_r97_dryfire", "1 action", Icon::Play, 1},
        {"wpn_r97_mech", "2 actions", Icon::Play, 1},      {"music_r97_sting", "Transition", Icon::Play, 1, 4}};
    if (studioConsole && tab != 4)
        data.eventRows = {data.eventRows[0], data.eventRows[2], data.eventRows[5]};
}
void captureFixture(String variant)
{
    if (variant == "drawer_cycle")
    {
        captureDrawers = true;
        variant = "eq";
    }
    profile = "Apex Season 3";
    bank = "wpn_weapons.mbnk";
    events = {"wpn_r97_fire", "wpn_r97_fire_end", "wpn_r97_reload", "wpn_r97_empty", "music_intro"};
    recent = {0, 2};
    buses = {{"", 0},       {"Gunfire", -3.2f}, {"Tails", -8},     {"Foley", -6},   {"Footsteps", -4},
             {"Voice", -2}, {"Music", -8},      {"Ambience", -12}, {"Reverb", -10}, {"Occlusion LPF", 0}};
    busIndex = 1;
    if (variant == "eq" || variant == "buses" || variant == "dsp" || variant == "project" || variant == "banks")
    {
        buses.insert(buses.begin() + 1, {"Weapons", 0});
        busIndex = 2;
    }
    auto &c = channel();
    c.current().fx = {library[fxGate], library[fxEq], library[fxCompress], library[fxWaveshaper], library[fxDelay]};
    c.slot = 1;
    c.current().fx[4].params[1].value = .35f;
    c.current().fx[1].a.bands = {{45, 0, .7f, 400, 1}, {110, 3.5f, .45f},       {420, -6, .8f},
                                 {2400, 4.5f, .6f},    {6500, 0, .8f, 2000, 3}, {14000, 0, .7f, 400, 2}};
    if (variant == "eq")
    {
        c.target = channels["Tails"].target = "Weapons";
        channels["Reverb"].current().fx = {library[fxReverb]};
        channels["Occlusion LPF"].current().fx = {library[fxLowpass]};
        c.current().fx[1].a.bands[3].hz = 2600;
        c.current().fx[1].a.bands[4].width = 1800;
        c.current().fx[4].bypass = true;
        eqCaptureData(c);
    }
    channels["Tails"].current().fx = {library[fxDelay], library[fxReverb]};
    channels["Foley"].current().fx = {library[fxLowpass]};
    channels["Voice"].current().fx = {library[fxGate], library[fxCompress]};
    channels["Ambience"].current().fx = {library[fxReverb]};
    presetName = "Gun punch EQ";
    presets[presetName] = c.paths;
    left = variant == "events" || variant == "flow" ? 1 : variant == "library" ? 3 : 2;
    tab = variant == "batch"                                                                               ? 4
          : variant == "flow"                                                                              ? 2
          : variant == "sound" || variant == "lanes_edit"                                                  ? 1
          : left == 1 || variant == "studio" || variant == "event" || variant == "audio" || variant == "c" ? 0
                                                                                                           : 3;
    if (tab != 3 && left == 2)
        left = 0;
    sheet = variant == "fx_sheet";
    studioConsole = variant == "mix" || variant == "mix_flow";
    if (studioConsole)
    {
        left = 0;
        tab = variant == "mix" ? 1 : 2;
    }
    consoleOnly = variant == "rack";
    mix = variant == "mixtab" || variant == "rack" || variant == "rack_lanes";
    mixDetails = false;
    eventEditor = variant != "c";
    studioDetails = variant == "eq" || variant == "project" || variant == "banks" || variant == "dsp";
    if (consoleOnly)
    {
        presetName = "Gunfire punch";
        c.current().fx.resize(3);
        // Miles implements compressor make-up as the following gain stage.
        c.current().fx.push_back(library[fxGainBlock]);
        c.current().fx[0].params[6].value = 10;
        mixParameterOrder = {"Occlusion", "Distance", "CodeValue", "Speed", "health_percent"};
        mixCaptureRoutes = {{"Gunfire", "Weapons"}, {"Tails", "Weapons"}};
        c.current().fx[1].a.bands[4].type = 0;
        c.paths.push_back({"Group Crunch", -6, {library[fxWaveshaper], library[fxLowpass]}});
        c.paths[1].fx[1].params[0].value = 4000;
        presets[presetName] = c.paths;
        channels["Tails"].current().fx = {library[fxEq], library[fxReverb]};
        channels["Foley"].current().fx = {library[fxHighpass]};
        channels["Reverb"].current().fx = {library[fxReverb]};
        channels["Occlusion LPF"].current().fx = {library[fxLowpass]};
        buses = {{"", 0}, {"Gunfire", -3.2f}, {"Tails", -6}, {"Foley", -8}, {"Reverb", -11.2f}, {"Occlusion LPF", -8}};
        parameter = "Occlusion";
        live = .62f;
        mixCaptureLive = .78f;
        c.target = "Occlusion LPF";
        c.route = -2.1f;
        c.send = -96;
        mappings["Gunfire/Occlusion/Route gain"] = {0, 1, .1f, {1, .95f, .60f, .35f}, 1};
        mappings["Gunfire/Occlusion/Send"] = {0, 1, .1f, {0, .05f, .55f, .86f, .92f}, 1};
        mixBreakpoints["Gunfire/Occlusion/Route gain"] = {0, .30f, .55f, 1};
        mixBreakpoints["Gunfire/Occlusion/Send"] = {0, .18f, .42f, .7f, 1};
        mappings["Gunfire/Distance/Gain"] = {};
        mappings["Gunfire/CodeValue/Pitch"] = {};
        mappings["Gunfire/Speed/Send"] = {};
        mappings["Gunfire/health_percent/Gain"] = {};
    }
    mixTree = false;

    lanes = variant == "mix" || variant == "lanes" || variant == "rack_lanes" || variant == "lanes_edit";
    if (lanes && tab == 3)
    {
        c.paths = {{"Main", 0, {library[fxCompress], library[fxEq]}},
                   {"Low band", -4, {library[fxLowpass], library[fxWaveshaper]}},
                   {"Air", -9, {library[fxHighpass], library[fxChorus]}}};
        c.paths[0].fx[1].a.bands = {{110, 3.5f}, {420, -6}, {2400, 4.5f}};
        c.paths[1].fx[0].params[0].value = 250;
        c.paths[2].fx[0].params[0].value = 6000;
        c.paths[2].fx[1].params[1].value = 11;
        if (mix)
            c.paths[1].fx[1].params[1].value = std::pow(10.f, -.3f);
        c.slot = 0;
    }
    if (variant == "project")
        drawer = Drawer::Project;
    if (variant == "banks")
        drawer = Drawer::Banks;
    dynamic = razor = variant == "lanes_edit";
    output = "Gunfire";
    view = lanes ? 0 : 2;
    duration = mix ? 2.4f : 1.87f;
    cursor = mix ? 1.204f : .412f;
    markIn = dynamic ? 1.05f : .055f;
    markOut = dynamic ? 1.50f : .648f;
    for (auto name : {"r97_fire_core_02", "r97_fire_mech_01", "r97_fire_sub", "r97_fire_tail_ext", "r97_shell_concrete",
                      "r97_room_verb", "r97_reload", "r97_fire_tail_int"})
    {
        Clip it{name};
        int i = int(clips.size());
        it.chosen = i < (mix ? 6 : 4) || tab == 4;
        it.end = i == 3 ? duration : .82f + .11f * (i % 4);
        it.delay = i == 4 ? .65f : i * .012f;
        it.gain = float(-(i % 5));
        it.fadeIn = i == 2 ? .14f : .002f;
        it.fadeOut = dynamic ? .12f : 0;
        if (mix)
        {
            constexpr float starts[] = {0, 0, 0, .12f, .67274f, .04819f};
            constexpr float ends[] = {.81544f, .43181f, .96f, 2.20726f, .71907f, 2.11089f};
            if (i < 6)
            {
                it.gain = 0;
                it.delay = starts[i];
                it.end = ends[i];
            }
        }
        else if (lanes)
        {
            it.end = i == 0 ? .58f : i == 1 ? .40f : i == 2 ? 1.64f : .34f;
            it.delay = i == 2 ? .04f : .012f * i;
            if (i == 2)
                it.shape = 1;
        }
        clips.push_back(it);
        if (i < 4)
            actions[0].push_back({"Play", name, it.delay * 1000});
    }
    if (variant == "c" || variant == "mix_flow")
    {
        loop = !studioConsole;
        expandedMixer = studioConsole;
        flowPeakDb = {{"Gunfire", "-2.4"}, {"Tails", "-10.2"}};
        flowMeterDb = {{"", "-4.1"}, {"Gunfire", "-6.0"}, {"Tails", "-14"}};
        flowEventCount = 214;
        flowEventTypes[5] = "Transition";
        flowPools["r97_fire_core"] = {0, 1};
        flowBanks = {{"my_weapons.mbnk", "38 events 41 sources 12.4 MB", "Valid"},
                     {"general.mbnk", "Stock Apex S3 3 812 events", "Read only"}};
        flowLibrary = "general.mbnk";
        bank = "my_weapons.mbnk";
        flowSourceTypes = {{6, "Sequence"}, {2, "Switch"}};
        flowEventLengths = {{0, "2.40 s"},     {1, "1.87 s"}, {2, "2.10 s"}, {3, "2.20 s"},
                            {4, "open ended"}, {5, "loop"},   {6, "0.12 s"}};
        flowFolders = {{"Weapons", 38, {0, 1, 4, 5, 6, 2, 7, 3}, true},
                       {"Footsteps", 124, {}, false},
                       {"Music", 12, {}, false},
                       {"Voice", 310, {}, false},
                       {"UI", 46, {}, false}};
        buses = {{"", 0},          {"Gunfire", -3.2f}, {"Tails", -6}, {"Foley", -8},    {"Footsteps", -4.8f},
                 {"Voice", -1.6f}, {"Music", -10.4f},  {"UI", -4},    {"Ambience", -8}, {"Reverb", -11.2f}};
        c.current().fx = channels["Tails"].current().fx = {library[fxGainBlock], library[fxLowpass]};
        if (studioConsole)
            c.current().fx.push_back(library[fxCompress]);
        voice = "weapon_fire";
        formatName = "Bink v2 48 kHz";
        emitter = shuffle = true;
        avoid = 1;
        parameter = "Occlusion";
        target = "Low-pass";
        live = .62f;
        mappings["Gunfire/Occlusion/Low-pass"] = {0, 1, .1f, {.1f, .2f, .62f, .82f, .9f}, 0};
        mappings["Gunfire/Distance/Gain"] = {};
        events = {"wpn_r97_fire",   "wpn_r97_fire_tail", "wpn_r97_reload", "wpn_r99_fire",
                  "music_lobby_01", "amb_kc_wind_lp",    "menu_click"};
        clips[0].name = "r97_fire_core_01";
        clips[1].name = "r97_fire_core_02";
        clips[1].end = .79f;
        clips[2].name = "r97_mech_surface";
        clips[3].end = 2.40f;
        clips[4].name = "r97_fire_core_03";
        clips[4].end = .85f;
        clips[5].name = "r97_fire_core_04";
        clips[5].end = .80f;
        for (int i : {0, 1, 4, 5})
        {
            clips[i].weight = i < 2 ? 30.f : 20.f;
            clips[i].gain = -3;
            clips[i].random = 1.2f;
        }
        for (auto material : {"metal", "grass", "concrete"})
        {
            Clip choice{"r97_mech_surface_" + String(material)};
            choice.end = .41f;
            clips.push_back(choice);
        }
        clips[7].end = 1.87f;
        clip = 1;
        sourceRoutes["r97_fire_tail_int"] = "Tails";
        sourceRoutes["r97_mech_surface"] = "Tails";
        recent = {0, 1, 2, 3, 4, 5, 6};
        for (int i = 1; i < int(events.size()); ++i)
            actions[i].push_back({"Play", clips[i].name});
        actions[1][0].target = clips[7].name;
        actions[2][0].target = clips[6].name;
        actions[3][0].target = clips[0].name;
        actions[6][0].target = clips[2].name;
        actions[0].resize(3);
        actions[0][0].target = "r97_fire_core";
        actions[0][1].target = "r97_fire_tail_int";
        actions[0][1].delay = 40;
        actions[0][2].kind = "Switch";
        actions[0][2].target = "r97_mech_surface";
        actions[0][2].delay = 0;
        if (!studioConsole)
        {
            events = {"wpn_r97_fire",    "wpn_r97_fire_tail", "wpn_r97_reload",
                      "wpn_r97_dryfire", "wpn_r97_mech",      "music_r97_sting"};
            recent = {0, 1, 2};
            actions[1].resize(2, actions[1].front());
            actions[2].resize(4, actions[2].front());
            actions[4].resize(2, actions[4].front());
        }
    }
    if (variant == "lanes_edit" || variant == "mix")
    {
        tab = 0;
        clips[0].end = dynamic ? .42f : .58f;
        if (studioConsole)
        {
            laneDragCursor = .436f;
            buses.resize(7);
            parameter = "Occlusion";
            target = "Low-pass";
            live = .62f;
            mappings["Gunfire/Occlusion/Low-pass"] = {0, 1, .1f, {.1f, .2f, .62f, .82f, .9f}, 0};
            formatName = "Bink v2 48 kHz";
            emitter = shuffle = true;
            clips[0].gain = -3;
        }
        clips[0].fadeIn = 0;
        snap = zero = dynamic;
        if (dynamic)
        {
            threshold = -24;
            laneDragCursor = .62f;
            markIn = .30f;
            markOut = .95f;
            laneRazor = {1.05f, 1.50f};
            laneMarkers = {{.412f, "shot"}, {1.2f, "tail"}};
        }
        clips[0].delay = dynamic ? 0.f : .025f;
        clips[1].name = "r97_fire_tail_int";
        clips[1].delay = dynamic ? .04f : .12f;
        clips[1].fadeIn = dynamic ? .25f : 0;
        clips[1].fadeOut = dynamic ? .30f : 0;
        clips[1].shape = 1;
        clips[1].end = dynamic ? 1.71f : 1.614f;
        clips[1].pitch = dynamic ? -2.f : 0.f;
        clips[1].gain = dynamic ? -12.3f : 0.f;
        clips[1].reverse = dynamic;
        clips[2].name = "r97_mech_surface";
        clips[2].fadeIn = clips[2].fadeOut = 0;
        clips[2].end = dynamic ? .35f : .435f;
        clips[2].delay = dynamic ? .01f : .05f;
        clips[2].loops = dynamic ? 2 : 1;
        clips[2].gain = -4;
        sourceRoutes[clips[2].name] = "Foley";
        sourceRoutes[clips[1].name] = "Tails";
        clips[3].chosen = false;
        clips[4].end = .50f;
        clips[4].delay = .70f;
        clips[7].name = "r97_reload_end";
        actions[0] = {{"Play", clips[0].name}, {"Play", clips[1].name, 40}, {"Switch", clips[2].name}};
        for (int i : {1, 3, 4})
        {
            Clip take = clips[0];
            take.name = "r97_fire_core_0" + std::to_string(i);
            take.end = .36f + .02f * (4 - i);
            take.chosen = false;
            clips.push_back(take);
        }
        if (studioConsole)
        {
            actions[0].push_back({"Set RTPC", "Occlusion", 25, .62f});
            actions[0].push_back({"Break", "r97_fire_core", 1452});
        }
        else
        {
            laneCaptureDrop = 4;
            laneSplitHover = .20f;
            Clip tail{"r97_fire_core_tail"};
            tail.end = .24f;
            tail.delay = .38f;
            tail.fadeIn = .04f;
            tail.fadeOut = .08f;
            tail.gain = -9.6f;
            clips.push_back(tail);
        }
    }
    if (tab == 4)
    {
        clip = 2;
        rename = "r97_fire_";
        clips.resize(24);
        for (int i = 0; i < 24; ++i)
        {
            auto &it = clips[i];
            int entry = i < 8 ? i + 1 : i < 14 ? i - 7 : i - 13;
            it.name = String(i < 8    ? "r97_fire_core_"
                             : i < 14 ? "r97_shell_concrete_"
                                      : "r97_mech_") +
                      (entry < 10 ? "0" : "") + std::to_string(entry);
            it.chosen = true;
            it.end = .70f + .05f * (i % 4);
            it.gain = 0;
        }
    }
    if (variant == "mixtab" || variant == "rack_lanes")
    {
        if (variant == "mixtab")
        {
            c.current().fx = {library[fxGainBlock], library[fxLowpass], library[fxCompress]};
            c.target = "Reverb";
            live = .62f;
            mixCaptureTransferName = "Soft clip";
            mixCaptureTransfer = {{0, .1f}, {.30f, .20f}, {.55f, .62f}, {.80f, .82f}, {1, .9f}};
        }
        buses[2].second = -6;
        buses[3].second = -8;
        buses[4].second = -4.8f;
        buses[5].second = -1.6f;
        buses[6].second = -10.4f;
        buses[7].second = -8;
        buses[8].second = -11.2f;
        buses[9] = {"Sidechain", -8};
        sourceRoutes["r97_fire_sub"] = "Low end";
        buses.insert(buses.begin() + 7, {"UI", -4});
        buses.emplace_back("Menu", -4);
        sourceRoutes["r97_fire_tail_ext"] = "Tails";
        sourceRoutes["r97_shell_concrete"] = "Foley";
        sourceRoutes["r97_room_verb"] = "Reverb send";
    }
    if (variant == "lanes_edit" || variant == "mix" || variant == "batch")
        laneBrowserFixture();
    audio.rate = 48000;
    audio.channels = variant == "c" || variant == "mix_flow" ? 2 : 1;
    unsigned seed = 123;
    float bass = 0, body = 0;
    for (int i = 0; i < int(duration * audio.rate); ++i)
    {
        seed = 1664525u * seed + 1013904223u;
        float t = float(i) / audio.rate;
        float envelope = .89f * std::exp(-3.2f * t);
        if (tab == 4)
            envelope = t > .63f ? 0.f : .85f * std::exp(-5.f * t);
        if (dynamic)
        {
            float onset = 0;
            for (float time : {.325f, .615f, .885f, 1.315f, 1.625f})
                if (time <= t)
                    onset = time;
            envelope = std::exp(-32.f * (t - onset));
        }
        if (audio.channels == 2)
            envelope = (1 - std::exp(-105 * t)) * std::exp(-4.55f * t) *
                       (1.02f + .14f * std::sin(760 * t) + .1f * std::sin(1540 * t));
        if (mix)
            envelope = .25f + .57f * std::exp(-7 * t) + .12f * std::exp(-13 * std::fmod(t, .32f));
        float noise = float(seed >> 16) / 32768 - 1;
        if (mix)
            noise *= .72f + .28f * std::sin(35 * t);
        float tone = .29f * std::sin(590 * t + 12 * std::sin(40 * t)) + .23f * std::sin(1290 * t) +
                     .16f * std::sin(470 * t) + .18f * std::sin(900 * t + 70 * std::sin(11 * t));
        if (audio.channels == 2)
        {
            bass += .03f * (noise - bass);
            body += .22f * (noise - body);
            tone = 1.66f * bass + .31f * body + .12f * std::sin(800 * t) - .19f * noise +
                   .12f * std::sin(3880 * t) * std::exp(-4 * t) + .09f * std::sin(11100 * t) * std::exp(-12 * t);
        }
        if (mix)
        {
            bass += .03f * (noise - bass);
            body += .22f * (noise - body);
            tone = 1.65f * bass + .48f * body + .065f * std::sin(2950 * t + 11 * std::sin(124 * t)) +
                   .035f * std::sin(12100 * t + 33 * std::sin(53 * t));
            envelope = .53f + .22f * std::sin(47 * t) + .18f * std::cos(195 * t);
        }
        audio.pcm.push_back((tone + .34f * noise) * envelope);
        if (audio.channels == 2)
        {
            if (i % 32 == 0)
                audio.stereoPeaks.push_back({});
            auto &pair = audio.stereoPeaks.back();
            pair[0] = std::max(pair[0], std::abs((tone + .65f * noise) * envelope));
            pair[1] = std::max(pair[1], std::abs((tone + .61f * noise) * envelope));
        }
    }
    if (variant == "eq" || variant == "fx_sheet")
    {
        // Shape broadband excitation for the analyzer with a gentle high-frequency roll-off.
        float low = 0;
        for (auto &sample : audio.pcm)
        {
            seed = 1664525u * seed + 1013904223u;
            low += .13f * (float(seed >> 16) / 32768 - 1 - low);
            sample = low;
        }
        for (int pass = 0; pass < (variant == "eq" ? 3 : 2); ++pass)
            Filter({variant == "eq" ? 41.f : 61.f, 0, .7f, 400, 1}, audio.rate).apply(audio.pcm);
        if (variant == "eq")
            Filter({67, 5, 1.6f}, audio.rate).apply(audio.pcm);
        Filter({variant == "eq" ? 10500.f : 11200.f, 0, .7f, 400, 2}, audio.rate).apply(audio.pcm);
    }
    audio.analyse();
    // Give each source its own cached audio, as for previously decoded bank assets.
    for (int i = 0; i < int(clips.size()); ++i)
    {
        auto &item = clips[i];
        if (i == clip && tab != 4 && !mix && !lanes)
            continue;
        item.asset = size_t(i + 1);
        Audio part;
        part.rate = audio.rate;
        part.length = variant == "mix" && i == 0 ? .79f : item.end;
        bool tail = item.name.find("tail") != String::npos || item.name.find("verb") != String::npos;
        // Durations of the audible parts in the batch reference, in centiseconds.
        constexpr int audible[] = {63, 65, 67, 69, 55, 68, 70, 71, 57, 58, 72, 74, 59, 61, 62, 77, 61, 63, 65, 66};
        float cutoff = tab == 4 ? .01f * audible[i % std::size(audible)] : item.end;
        float texture = 1;
        for (int j = 0; j < int(part.rate * part.length); ++j)
        {
            seed = 1664525u * seed + 1013904223u;
            float t = float(j) / part.rate;
            float noise = float(seed >> 16) / 32768 - 1;
            float decay = std::exp(-(4.7f + .9f * (i % 3)) * t / item.end);
            if (tab != 4 && j % 96 == 0)
                texture = .51f + .49f * std::abs(noise);
            float progress = item.reverse ? 1 - t / item.end : t / item.end;
            float envelope = tail ? .12f + .44f * progress : decay;
            if (variant == "c" || variant == "mix_flow")
                envelope = tail ? 5.1f * progress * std::exp(-3.8f * progress)
                                : (1 - std::exp(-100.f * progress)) * std::exp(-3.35f * progress);
            if (variant == "mix" || variant == "lanes_edit")
            {
                // Short attacks with an exponential body. Reflections build more slowly.
                if (j % 96 == 0)
                    texture = .50f + .50f * std::abs(noise);
                float u = item.reverse ? 1 - progress : progress;
                if (tail)
                    envelope = std::min(u * 7.5f, 1.f) * .55f * std::exp(-1.39f * u);
                else
                    envelope = std::min(progress * 34.f, 1.f) * .94f * std::exp(-3.55f * progress);
            }
            if (mix)
            {
                float u = t / item.end;
                float attack = std::min(1.f, u * (tail ? 4.5f : 40.f));
                float decayRate = i == 1 ? 6.8f : i == 2 ? 3.2f : 4.5f;
                envelope = attack * (tail ? .26f * (1 - u) : .94f * std::exp(-decayRate * u));
                texture = .77f + .13f * std::sin(330 * t) + .08f * std::cos(610 * t);
            }
            if (tab == 4)
            {
                if (j % 270 == 0)
                    texture = .48f + .52f * std::abs(noise);
                envelope = t >= cutoff ? 0.f : std::min(1.f, 36.f * progress) * std::exp(-3.6f * progress);
            }
            if (variant == "mix_flow" && (i == 4 || i == 5))
                envelope = .75f + .2f * std::sin(43 * t);
            if (variant == "mix_flow" && i == 6)
                envelope = .25f + .68f * std::abs(std::sin(16 * t));
            float v = noise * envelope * texture;
            part.pcm.push_back(v);
            part.maximum = std::max(part.maximum, std::abs(v));
        }
        if (tab == 4)
        {
            // Set each example's RMS and transient independently so the normal
            // overview measurement path has a range of crest factors to display.
            part.measure();
            part.shortTerm.clear();
            float gain = linear(-17.2f - .6f * (i % 4) - part.integrated);
            part.maximum = linear(-3.1f - .7f * (i % 3));
            for (float &sample : part.pcm)
                sample = std::clamp(sample * gain, -part.maximum, part.maximum);
            part.pcm[part.pcm.size() / 40] = part.maximum;
        }
        part.measure();
        native.remember(item.asset, part);
    }
    if (sheet)
    {
        sheetEffects = library;
        sheetEffects[fxDelay].params[1].value = .35f;
        sheetEffects[fxLfeLowpass].params[1].value = 4;
        sheetEffects[fxConvolver].impulse = impulsePath = "hall_large.wav";
        impulsePreview.rate = audio.rate;
        impulsePreview.length = 2.8f;
        for (int i = 0; i < int(impulsePreview.length * audio.rate); ++i)
        {
            seed = 1664525u * seed + 1013904223u;
            float t = float(i) / audio.rate;
            float envelope = (1 - std::exp(-7 * t)) * std::exp(-1.6f * t);
            impulsePreview.pcm.push_back((float(seed >> 16) / 32768 - 1) * envelope);
        }
    }
    processed = audio;
    peak = variant == "mix" ? .86f : .89f;
    if (mix)
    {
        peak = .902f;
        processed.interpolatedPeak = peak;
        processed.integrated = -16.8f;
        processed.shortTerm.assign(24, -14.2f);
        mixCaptureDb = {{"", -4.1f}, {"Gunfire", -6}, {"Tails", -14}, {"Foley", -21}};
        mixCaptureHold = {{"", .86f}, {"Gunfire", .80f}, {"Tails", .60f}, {"Foley", .40f}};
#include "reaudition_mix_audition.inl"
    }
    for (int i = 0; i < int(buses.size()); ++i)
    {
        if (mix)
        {
            // Left, right and peak hold on each reference meter's own scale.
            constexpr std::array<float, 3> rackBars[] = {{171, 163, 184}, {154, 146, 167}, {101, 96, 114},
                                                         {66, 62, 79},    {83, 79, 96},    {44, 41, 57}};
            constexpr std::array<float, 3> consoleBars[] = {{179, 170}, {161, 152}, {105, 100}, {69, 65}, {27, 26}, {},
                                                            {},         {},         {46, 43},   {87, 83}, {23, 21}, {}};
            auto bars = consoleOnly ? rackBars[i % std::size(rackBars)] : consoleBars[i % std::size(consoleBars)];
            for (float &value : bars)
                value /= consoleOnly ? 220.f : 230.f;
            auto &key = buses[i].first;
            mixCaptureStrips[key] = bars;
            constexpr std::array<float, 2> deck[] = {{.78f, .74f}, {.70f, .66f}, {.45f, .48f}, {.30f, .28f}};
            if (consoleOnly && key.empty())
                captureLevels[key] = {.76f, .72f};
            else if (!consoleOnly && i < int(std::size(deck)))
                captureLevels[key] = deck[i];
            else
                captureLevels[key] = {bars[0], bars[1]};
            continue;
        }
        float level = .82f - .1f * (i % 6);
        if (variant == "mix")
        {
            constexpr float levels[] = {.76f, .70f, .46f, .30f, .12f, 0, 0};
            level = levels[i];
        }
        captureLevels[buses[i].first] = {level, level * .91f};
        if (variant == "mix" && i == 0)
            captureLevels[""] = {.76f, .72f};
    }
    if (variant == "c" || variant == "mix_flow")
    {
        peak = linear(-6.2f);
        running = true;
        flowHeldLevels = {{"", .86f}, {"Gunfire", .8f}, {"Tails", .6f}};
        flowExample = &flowExampleAudio(studioConsole);
        for (auto &value : processed.shortTerm)
            value = -14.2f;
        processed.integrated = -16.8f;
        processed.interpolatedPeak = linear(-.9f);
        captureLevels[""] = {.773f, .733f};
        flowTransportLevels = {66.f / 90, 62.f / 90};
        flowBusLevels = {{"Gunfire", .72f}, {"Tails", .46f}};
        captureLevels["Gunfire"] = {84.f / 120, 79.f / 120};
        captureLevels["Tails"] = {54.f / 120, 57.f / 120};
        captureLevels["Foley"] = {.30f, .28f};
        captureLevels["Footsteps"] = {.12f, .11f};
        for (auto name : {"Voice", "Music", "UI"})
            captureLevels[name] = {};
        captureLevels["Ambience"] = {.20f, .18f};
        captureLevels["Reverb"] = {.375f, .36f};
    }
}
