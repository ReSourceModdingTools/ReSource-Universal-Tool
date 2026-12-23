static float hzAt(float x)
{
    return 20 * std::pow(1200.f, x);
}
static float xAt(float hz)
{
    return std::log(hz / 20) / std::log(1200.f);
}
// Bandpass is shown as its own colored trace in the tone overview.
bool cascade = false;
float response(Effect &fx, float x, bool overview = false)
{
    if (fx.bypass)
        return 0;
    float hz = hzAt(x), v = 0;
    if (fx.name == "EQ")
    {
        int rate = audioRate();
        auto &bands = fx.curve().bands;
        bool shaping = overview && std::any_of(bands.begin(), bands.end(), [](const Band &b) { return b.type != 3; });
        for (auto &b : bands)
            if (!shaping || b.type != 3)
                v += Filter(b, rate).magnitude(hz, rate);
        return v;
    }
    auto &p = fx.params;
    float a = p.empty() ? 0 : p[0].value;
    if (fx.name == "GainBlock")
        return (x - .5f) * 34 + a;
    if (fx.name == "Compress")
    {
        float db = 48 * (x - 1);
        return 16 + (db > a ? a + (db - a) / p[1].value : db);
    }
    if (fx.name == "Gate")
        return 12 + (96 * (x - 1) < a ? p[2].value : p[3].value);
    if (fx.name == "Highpass")
        return std::min(0.f, 12 * std::log2(hz / a));
    if (fx.name == "Lowpass" || fx.name == "LFE Lowpass")
        return std::min(0.f, 12 * std::log2(a / hz));
    if (fx.name == "Bandpass")
        return -12 * std::abs(hz - a) / p[1].value;
    if (fx.name == "Waveshaper")
        return 18 * std::clamp((x - a) * 3, -p[1].value, p[1].value);
    if (fx.name == "Reverb")
        return x < a ? -17 : 16 - 40 * (x - a) / std::max(.001f, p[1].value);
    if (fx.name == "Delay")
        return std::fmod(x * 2000, std::max(1.f, a)) < 12 ? 14 : -14;
    if (fx.name == "Convolver")
        return 0;
    bool chorus = fx.name == "Chorus";
    return 12 * std::sin(x * 6.2831853f * (chorus ? p[1].value : a)) * (chorus ? p[2].value : p[1].value);
}
std::vector<Effect> sheetEffects;
String impulsePath;
Audio impulsePreview;
std::future<Audio> impulseRead;
static ImU32 editorColor(const String &name)
{
    if (name == "Gate" || name == "Waveshaper")
        return red;
    if (name == "Reverb" || name == "Convolver")
        return blue;
    if (name == "Delay" || name == "Chorus")
        return green;
    if (name == "Flanger" || name == "Bandpass")
        return hue(3);
    if (name == "Compress")
        return hue(1);
    return gold;
}
void plot(Effect &fx, float h, bool mini = false, bool editor = false)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto pos = GetCursorScreenPos();
    float w = std::max(30.f, GetContentRegionAvail().x);
    auto pt = [&](float x, float db) {
        return ImVec2(pos.x + x * w, pos.y + h * std::clamp(.5f - db / 40, 0.f, 1.f));
    };
    InvisibleButton("plot", {w, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    d->AddRectFilled(pos, pt(1, -20), dark, 3);
    d->PushClipRect(pos, pt(1, -20), true);
    bool eq = fx.name == "EQ";
    auto color = editor ? editorColor(fx.name) : effectColor(fx.name);
    if (editor && fx.name == "Convolver")
    {
        if (impulseRead.valid() && impulseRead.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            impulsePreview = impulseRead.get();
        if (fx.impulse != impulsePath && !impulseRead.valid() && !GetIO().WantTextInput)
        {
            impulsePreview = {};
            impulsePath = fx.impulse;
            if (!impulsePath.empty())
                impulseRead = std::async(std::launch::async, Audio::read, impulsePath);
        }
        const auto &ir = impulsePreview;
        labelAt({pos.x + 8, pos.y + 4}, w - 16, 22,
                fx.impulse.empty()    ? "Select an impulse WAV"
                : impulseRead.valid() ? "Loading"
                : ir.error.empty()    ? fx.impulse + "   " + number(ir.length, "%.2f s")
                                      : ir.error,
                muted);
        if (!ir.pcm.empty() && fx.impulse == impulsePath)
        {
            float center = pos.y + h * .55f;
            for (int j = 0; j < int(w); ++j)
            {
                float radius = 0;
                for (int k = 0; k < 32; ++k)
                    radius = std::max(radius, std::abs(ir.sample(ir.length * (j + k / 32.f) / w)));
                radius *= h * .40f;
                d->AddLine({pos.x + j, center - radius}, {pos.x + j, center + radius}, tint(color, .76f));
            }
        }
        d->PopClipRect();
        return;
    }
    if (editor && !fx.params.empty())
    {
        auto &primary = fx.params[0];
        auto &value = primary.value;
        float u = std::clamp((GetIO().MousePos.x - pos.x) / w, 0.f, 1.f);
        float v = std::clamp(1 - (GetIO().MousePos.y - pos.y) / h, 0.f, 1.f);
        // Keep the grabbed handle stable even when two control points cross.
        auto key = GetID("secondary handle");
        if (IsItemActivated())
        {
            bool second = false;
            if (fx.name == "Lowpass")
                second = std::abs(u - xAt(sheetEffects[fxHighpass].params[0].value)) < std::abs(u - xAt(value));
            if (fx.name == "Compress")
                second = u > 1 + .68f * value / 96;
            if (fx.name == "Gate")
                second = v < .12f;
            if (fx.name == "Reverb")
                second = v < .36f;
            if (fx.name == "Delay")
                second = u > .05f + 1.5f * std::clamp(value / 800, .06f, .5f);
            GetStateStorage()->SetBool(key, second);
        }
        if (IsItemActive() && IsMouseDragging(0))
        {
            bool second = GetStateStorage()->GetBool(key);
            if (fx.name == "Lowpass" || fx.name == "Bandpass" || fx.name == "LFE Lowpass")
            {
                if (fx.name == "Lowpass" && second)
                    sheetEffects[fxHighpass].params[0].value = hzAt(u);
                else
                    value = hzAt(u);
                if (fx.name == "LFE Lowpass")
                    fx.params[1].value = std::round(std::clamp(1 + (.5f - v) * 16, 1.f, 8.f));
            }
            else if (fx.name == "Gate" && second)
                fx.params[1].value = std::clamp((u - 1) * 96 - value, -96.f, 0.f);
            else if (fx.name == "Compress" && second)
            {
                float threshold = 1 + value / 96;
                float rise = (v - .05f) / .9f - threshold;
                fx.params[1].value = std::clamp(.65f * (1 - threshold) / std::max(.0001f, rise), 1.f, 30.f);
            }
            else if (fx.name == "Gate" || fx.name == "Compress")
                value = (u - 1) * 96;
            else if (fx.name == "Reverb" && second)
                fx.params[1].value = std::clamp((u - value) * 3, 0.f, 12.f);
            else if (fx.name == "Reverb" || fx.name == "Waveshaper")
                value = u;
            else if (fx.name == "Delay" && second)
                fx.params[1].value = std::clamp((v - .05f) / .9f, 0.f, 1.f);
            else if (fx.name == "Delay")
                value = (u - .05f) * 800;
            value = std::clamp(value, primary.lo, primary.hi);
        }
    }
    const auto &signal = post ? processed : audio;
    if (editor && fx.name == "Gate")
    {
        float u = 1 + fx.params[0].value / 96;
        d->AddRectFilled(pt(u + fx.params[1].value / 96, 20), pt(u, -20), tint(color, .12f));
        labelAt(pt(u + .01f, 20), w * (1 - u), 21, "Threshold and hysteresis", muted);
    }
    if (editor && (fx.name == "Lowpass" || fx.name == "Bandpass") && !signal.spectrum.empty() && signal.length > 0)
    {
        auto &frame = signal.spectrum[std::min(signal.spectrum.size() - 1,
                                               size_t(cursor / signal.length * signal.spectrum.size()))];
        for (int j = 0; j < 31; ++j)
        {
            float a = j / 31.f, b = (j + 1) / 31.f;
            d->AddQuadFilled(pt(a, frame[j] * 38 - 20), pt(b, frame[j + 1] * 38 - 20), pt(b, -20), pt(a, -20),
                             tint(gold, .08f));
        }
    }
    if (mini && h > 48 && editor)
    {
        for (int j = 1; j < 6; ++j)
        {
            float u = j / 6.f;
            d->AddLine(pt(u, 20), pt(u, -20), tint(grid, .45f));
            d->AddLine(pt(0, 40 * u - 20), pt(1, 40 * u - 20), tint(grid, .45f));
        }
        if (fx.name == "Gate" || fx.name == "Compress")
            d->AddLine(pt(0, -18), pt(1, 18), tint(ink, .14f));
    }
    if (!mini)
    {
        for (int i = -12; i <= 12; i += 6)
        {
            auto a = pt(0, float(i)), b = pt(1, float(i));
            d->AddLine(a, b, i ? tint(grid, .65f) : ui::tok().faint);
            labelAt({b.x - 38, b.y - 17}, 34, 17, number(float(i), "%+.0f"), ui::tok().dim, 1);
        }
        if (eq)
        {
            for (int f : {50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000})
            {
                float x = xAt(float(f));
                d->AddLine(pt(x, 20), pt(x, -20), grid);
                labelAt({std::min(pos.x + w - 38, pos.x + x * w - 18), pos.y + h - 20}, 38, 20,
                        (f >= 1000 ? std::to_string(f / 1000) + "k" : std::to_string(f)), ui::tok().dim, .5f);
            }
            // Resolve the current audio window at the graph frequencies. The
            // overview spectrum is deliberately coarser for long timelines.
            std::array<float, 4096> window{};
            int center = int(std::clamp(cursor, 0.f, signal.length) * signal.rate);
            for (int j = 0; j < int(window.size()); ++j)
            {
                int sample = center + j - 2048;
                if (sample >= 0 && sample < int(signal.pcm.size()))
                    window[j] = signal.pcm[sample] * (.5f - .5f * std::cos(j * 6.2831853f / 4096));
            }
            ImVec2 prev = pt(0, -20);
            double smoothed = 0;
            for (int i = 0; !signal.pcm.empty() && i <= 240; i++)
            {
                float x = i / 240.f;
                double coeff = 2 * std::cos(6.28318530718 * hzAt(x) / signal.rate);
                double a = 0, b = 0;
                for (float value : window)
                {
                    double v = value + coeff * a - b;
                    b = a;
                    a = v;
                }
                double power = (a * a + b * b - coeff * a * b) / (1024.0 * 1024.0);
                smoothed = i ? std::lerp(smoothed, power, .51) : power;
                float db =
                    hzAt(x) > signal.rate * .5f ? -20.f : 21.f + 5.f * float(std::log10(std::max(1e-8, smoothed)));
                auto q = pt(x, db);
                if (i)
                    d->AddQuadFilled(prev, q, pt(x, -20), pt((i - 1) / 240.f, -20), tint(gold, .12f));
                d->AddLine(prev, q, tint(gold, .25f));
                prev = q;
            }
            int index = 0;
            for (auto &b : fx.curve().bands)
            {
                auto c = tint(hue(index++), .68f);
                const int rate = audioRate();
                const Filter filter(b, rate);
                for (int j = 0; j <= 150; j++)
                {
                    float u = j / 150.f;
                    d->PathLineTo(pt(u, filter.magnitude(hzAt(u), rate)));
                }
                d->PathStroke(c, 0, 1.2f);
            }
            if (measured)
                labelAt({pos.x + 6, pos.y + 2}, w - 12, 20,
                        signal.pcm.empty() ? "No signal"
                        : post             ? "Post FX"
                                           : "Pre FX",
                        ink);
        }
    }
    if (mini && fx.name == "Delay" && !fx.bypass)
    {
        float spacing = std::clamp(fx.params[0].value / 800, .06f, .5f);
        ImVec2 previous{};
        if (editor)
            d->AddLine(pt(.03f, -18), pt(.03f, 18), muted, 3);
        for (int i = 0; i < 16; ++i)
        {
            float x = .05f + (i + int(editor)) * spacing;
            if (x >= 1)
                break;
            auto tip = pt(x, 36 * std::pow(fx.params[1].value, float(i)) - 18);
            d->AddLine(pt(x, -18), tip, color, 4);
            if (editor)
            {
                if (i)
                    d->AddLine(previous, tip, tint(color, .65f), 1.5f);
                if (i < 2)
                {
                    d->AddCircleFilled(tip, 6, dark);
                    d->AddCircle(tip, 6, color, 20, 2);
                    labelAt({tip.x + 10, tip.y - 7}, w * (1 - x) - 12, 18, i ? "Feedback" : "Time", muted);
                }
            }
            previous = tip;
        }
        d->PopClipRect();
        return;
    }
    if (editor && fx.name == "LFE Lowpass")
    {
        int rate = audioRate();
        Filter single({fx.params[0].value, 0, .7071f, 400, 2}, rate);
        for (int n = 1; n <= 8; ++n)
        {
            for (int j = 0; j <= 120; ++j)
            {
                float x = j / 120.f;
                d->PathLineTo(pt(x, .5f * n * single.magnitude(hzAt(x), rate)));
            }
            d->PathStroke(tint(color, .20f), 0, 1);
        }
    }
    int count = mini && !editor ? 54 : 240;
    auto sample = [&](float u) {
        if (editor && (fx.name == "Lowpass" || fx.name == "Bandpass" || fx.name == "LFE Lowpass"))
        {
            int rate = audioRate();
            auto filter = [&](float cutoff, int type, float width = 400) {
                return Filter({cutoff, 0, .7071f, width, type}, rate).magnitude(hzAt(u), rate);
            };
            float cutoff = fx.params[0].value;
            if (fx.name == "Lowpass")
                return .5f * (filter(cutoff, 2) + filter(sheetEffects[fxHighpass].params[0].value, 1));
            if (fx.name == "Bandpass")
                return .5f * filter(cutoff, 3, fx.params[1].value);
            return .5f * filter(cutoff, 2) * std::round(fx.params[1].value);
        }
        if (editor && fx.name == "Compress")
        {
            float threshold = 1 + fx.params[0].value / 96;
            return 36 * (std::min(u, threshold) + std::max(0.f, u - threshold) / fx.params[1].value) - 18;
        }
        if (mini && fx.name == "Gate" && !fx.bypass)
            return 36 * (u >= 1 + fx.params[0].value / 96 ? u : 0) - 18;
        if (mini && fx.name == "Reverb" && !fx.bypass)
        {
            auto &params = fx.params;
            float t = u - params[0].value;
            return t < 0 ? -19.f : 36 * std::exp(-t * 9 / std::max(.01f, params[1].value)) - 19;
        }
        if (!eq || !measured || mini)
            return response(fx, u, eq && !cascade);
        if (signal.spectrum.empty())
            return 0.f;
        auto &frame = signal.spectrum[std::min(signal.spectrum.size() - 1,
                                               size_t(cursor / signal.length * signal.spectrum.size()))];
        float index = std::clamp(std::log(hzAt(u) / 40) / std::log(signal.rate * .48f / 40) * 31, 0.f, 31.f);
        int leftBin = std::min(30, int(index));
        float magnitude = std::lerp(frame[leftBin], frame[leftBin + 1], index - leftBin);
        return -20 + 40 * magnitude;
    };
    // Each segment starts where the previous one ended, so every curve point is evaluated once.
    auto a = pt(0, sample(0));
    for (int i = 0; i < count; i++)
    {
        float x = float(i) / count, y = float(i + 1) / count;
        auto b = pt(y, sample(y));
        if (eq)
            d->AddQuadFilled(a, b, {b.x, pos.y + h}, {a.x, pos.y + h}, tint(gold, .10f));
        if (editor && fx.name == "Reverb")
            d->AddQuadFilled(a, b, pt(y, -20), pt(x, -20), tint(color, .2f));
        d->AddLine(a, b, eq ? IM_COL32(247, 207, 93, 255) : color, mini && !editor ? 1.6f : 2.2f);
        a = b;
    }
    if (mini && h > 120 && !fx.bypass)
    {
        auto handle = [&](float x, float db) {
            ImVec2 q = pt(x, db);
            d->AddCircleFilled(q, 6, dark);
            d->AddCircle(q, 6, color, 20, 2);
        };
        if (editor && fx.name == "Compress")
        {
            float u = 1 + fx.params[0].value / 96;
            handle(u, u * 36 - 18);
            handle(u + (1 - u) * .65f, (u + (1 - u) * .65f / fx.params[1].value) * 36 - 18);
        }
        else if (editor && fx.name == "Reverb")
        {
            float start = fx.params[0].value, decay = fx.params[1].value;
            handle(start, 17);
            handle(std::min(.99f, start + decay / 3), 36 * std::exp(-3.f) - 19);
            labelAt(pt(start + .03f, 20), 100, 19, "Pre-delay", muted);
            labelAt(pt(std::min(.87f, start + decay / 3), -12), 76, 19, "Decay", muted);
        }
        else if (editor && fx.name == "Waveshaper")
        {
            handle(fx.params[0].value, 0);
        }
        else if (editor && fx.name == "Lowpass")
        {
            handle(xAt(fx.params[0].value), 0);
            handle(xAt(sheetEffects[fxHighpass].params[0].value), 0);
        }
        else if (fx.name == "Compress")
        {
            float u = 1 + fx.params[0].value / 48;
            if (u > 0)
                handle(u, response(fx, u));
        }
        else if (fx.name == "Gate")
        {
            float u = 1 + fx.params[0].value / 96;
            handle(u, u * 36 - 18);
            if (editor)
                handle(u + fx.params[1].value / 96, -18);
        }
        else if (fx.name == "Lowpass" || fx.name == "Highpass" || fx.name == "Bandpass" || fx.name == "LFE Lowpass")
            handle(xAt(fx.params[0].value), 0);
    }
    if (!mini)
    {
        auto &io = GetIO();
        float x = std::clamp((io.MousePos.x - pos.x) / w, 0.f, 1.f);
        float gain = std::clamp(40 * ((pos.y - io.MousePos.y) / h + .5f), gainFloorDb, gainCeilDb);
        if (eq)
        {
            auto &bs = fx.curve().bands;
            band = std::clamp(band, 0, std::max(0, int(bs.size()) - 1));
            // Fan out coincident handles without changing the underlying filter frequencies.
            static std::vector<ImVec2> handles;
            handles.assign(bs.size(), {});
            for (int i = 0; i < int(bs.size()); i++)
            {
                auto &b = bs[i];
                auto p = pt(xAt(b.hz), b.type ? 0 : b.gain);
                p.x = std::clamp(p.x, pos.x + 12, pos.x + w - 12);
                p.y = std::clamp(p.y, pos.y + 12, pos.y + h - 12);
                const auto anchor = p;
                for (int offset = 1; offset < 25; ++offset)
                {
                    bool free = true;
                    for (int j = 0; j < i; j++)
                        if (std::hypot(handles[j].x - p.x, handles[j].y - p.y) < 26)
                        {
                            free = false;
                            break;
                        }
                    if (free)
                        break;
                    p.x = std::clamp(anchor.x + ((offset + 1) / 2) * (offset % 2 ? 27.f : -27.f), pos.x + 13,
                                     pos.x + w - 13);
                }
                handles[i] = p;
                bool nearNode = IsItemHovered() && std::hypot(p.x - io.MousePos.x, p.y - io.MousePos.y) < 13;
                if (nearNode)
                {
                    if (IsMouseClicked(0) || IsMouseClicked(1) || io.MouseWheel)
                        band = i;
                    if (IsMouseClicked(1))
                        b.type = (b.type + 1) % 4;
                    b.q = std::clamp(b.q + io.MouseWheel * .04f, .01f, 1.f);
                }
                d->AddCircleFilled(p, 13, dark);
                d->AddCircleFilled(p, 10.5f, hue(i));
                labelAt({p.x - 11, p.y - 11}, 22, 22, std::to_string(i + 1), dark, .5f);
                if (band == i)
                {
                    d->AddCircle(p, 13, accent(), 0, 1.6f);
                    String text = compact(b.hz) + " Hz  " + number(b.gain, "%.1f dB") + "  Q " + number(b.q);
                    float len = CalcTextSize(text.c_str()).x + 12;
                    float leftX = std::clamp(p.x - len / 2, pos.x, std::max(pos.x, pos.x + w - len));
                    float top = p.y + 40 < pos.y + h ? p.y + 15 : p.y - 38;
                    if (bs.size() > 6)
                        top = pos.y + 1;
                    d->AddRectFilled({leftX, top}, {leftX + len, top + 22}, dark, 4);
                    labelAt({leftX, top}, len, 22, text, ink, .5f);
                }
            }
            if (!bs.empty() && IsItemActive() && IsMouseDragging(0))
            {
                auto &b = bs[band];
                b.hz = hzAt(x);
                if (snap)
                    b.hz = std::clamp(440 * std::exp2(std::round(12 * std::log2(b.hz / 440)) / 12), 20.f, 24000.f);
                if (!b.type)
                    b.gain = snap ? std::round(gain) : gain;
            }
        }
        else if (!fx.params.empty())
        {
            for (int i = 0; i < int(fx.params.size()); i++)
            {
                auto &p = fx.params[i];
                float u = (p.value - p.lo) / (p.hi - p.lo);
                float y = pos.y + (i + 1) * h / (fx.params.size() + 1);
                d->AddCircleFilled({pos.x + w * u, y}, 6, blue);
                d->AddText({pos.x + 8, y - 15}, ink, p.name);
                if (IsItemActive() && std::abs(io.MousePos.y - y) < h / (2 * (fx.params.size() + 1)))
                    p.value = p.lo + x * (p.hi - p.lo);
            }
        }
    }
    d->PopClipRect();
}
#include "reaudition_bands.inl"
std::map<String, std::vector<Path>> presets;
std::set<String> favourites;
#include "reaudition_presets.inl"
bool presetTools = false;
void presetsBar()
{
    using namespace ImGui;
    auto &c = channel();
    auto loadPreset = [&](auto it) {
        savedName = presetName = it->first;
        c.paths = it->second;
        c.lane = c.slot = 0;
    };
    if (ui::icon_button("previous", Icon::ChevronLeft, "Previous preset") && !presets.empty())
    {
        auto it = presets.lower_bound(presetName);
        if (it == presets.begin())
            it = presets.end();
        loadPreset(--it);
    }
    next();
    SetNextItemWidth(142);
    InputTextWithHint("##preset", "Preset", &presetName);
    RSR_TUT_STRING("reaudition.mix.preset_name", &presetName);
    next();
    if (ui::icon_button("next", Icon::ChevronRight, "Next preset") && !presets.empty())
    {
        auto it = presets.upper_bound(presetName);
        loadPreset(it == presets.end() ? presets.begin() : it);
    }
    next();
    BeginDisabled(presetName.empty());
    if (ui::icon_button("pin", Icon::Pin, "Favourite", favourites.contains(presetName)) &&
        !favourites.erase(presetName))
        favourites.insert(presetName);
    next();
    if (ui::icon_button("save", Icon::Download, "Save"))
    {
        presets[savedName = presetName] = c.paths;
        saveStudio();
    }
    next();
    EndDisabled();
    if (ui::icon_button("more", Icon::More, "Preset options", presetTools))
        presetTools = !presetTools;
    if (presetTools)
    {
        if (pick("Save as") && !presetName.empty())
            presets[savedName = presetName] = c.paths;
        RSR_TUT_TARGET("reaudition.mix.preset_save_as");
        next();
        if (pick("Rename") && !presetName.empty() && savedName != presetName)
        {
            presets.erase(savedName);
            presets[savedName = presetName] = c.paths;
        }
        next();
        if (pick("Export JSON"))
            copyChain();
        RSR_TUT_TARGET("reaudition.mix.preset_export");
        next();
        if (pick("Import JSON"))
            pasteChain();
        TextDisabled("Import and export use the clipboard");
        if (pick("Duplicate"))
        {
            presetName += " copy";
            presets[presetName] = c.paths;
        }
        next();
        if (pick("Reset"))
        {
            c.paths = {{}};
            c.slot = c.lane = 0;
        }
        RSR_TUT_TARGET("reaudition.mix.preset_reset");
        next();
        if (pick("Restore") && presets.contains(presetName))
            loadPreset(presets.find(presetName));
        RSR_TUT_TARGET("reaudition.mix.preset_restore");
        next();
        if (pick("Delete preset"))
            presets.erase(presetName);
    }
}
void addEffect(int id, const Effect *custom = nullptr)
{
    auto &c = channel();
    auto &fx = c.current().fx;
    if (fx.size() >= 8)
    {
        notice = "Path full. Add a parallel path.";
        return;
    }
    c.slot = int(fx.size());
    fx.push_back(custom ? *custom : library[id]);
    sheet = false;
    tab = 3;
    mix = false;
}
void effects()
{
    using namespace ImGui;
    for (int i = 0; i < int(library.size()); i++)
    {
        auto &e = library[i];
        if (!matches(e.name, search))
            continue;
        PushID(i);
        if (pick(e.name.c_str(), false, -1))
            addEffect(i);
        if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            SetDragDropPayload("RVFX", &i, sizeof i);
            EndDragDropSource();
        }
        PopID();
    }
}
bool sheetTools = false;
#include "universal_reaudition_fx_sheet.inl"
void rack()
{
    using namespace ImGui;
    auto &c = channel();
    bool inlineTools = !lanes && !sheet && !curves && !presetTools && c.paths.size() == 1 && !c.current().fx.empty() &&
                       GetContentRegionAvail().x > 885;
    if (!inlineTools && (!sheet || sheetTools))
    {
        presetsBar();
        if (!presetTools)
            next();
        if (ui::icon_button("library", Icon::Plus, "Add effect", sheet))
            sheet = !sheet;
        next();
        if (ui::icon_button("newPath", Icon::Layers, "Add path") && c.paths.size() < 8)
        {
            c.lane = int(c.paths.size());
            c.paths.push_back({"Path " + std::to_string(c.lane + 1)});
            c.slot = 0;
        }
        next();
        if (ui::icon_button("removePath", Icon::Minus, "Remove path") && c.paths.size() > 1)
        {
            c.paths.erase(c.paths.begin() + c.lane);
            c.lane = c.slot = 0;
        }
        next();
        toggle("RTPC", curves);
        RSR_TUT_TARGET("reaudition.mix.rtpc");
    }
    if (sheet)
    {
        effectSheet();
        return;
    }
    if (curves)
    {
        automation();
        return;
    }
    if (!lanes && !inlineTools)
    {
        if (!presetTools && GetContentRegionAvail().x > 620 && c.paths.size() <= 3)
            next();
        float pathWidth = std::min(92.f, (GetContentRegionAvail().x + 5) / c.paths.size() - 5);
        for (int i = 0; i < int(c.paths.size()); i++)
        {
            if (i)
                next();
            PushID(i);
            if (pick(c.paths[i].name.c_str(), i == c.lane, pathWidth))
            {
                c.lane = i;
                c.slot = 0;
            }
            PopID();
        }
    }
    for (int k = 0; k < int(c.paths.size()); k++)
    {
        if (!lanes && k != c.lane)
            continue;
        PushID(k);
        auto &pathRow = c.paths[k];
        auto &row = pathRow.fx;
        if (lanes)
        {
            if (pick(pathRow.name.c_str(), k == c.lane, 108))
            {
                c.lane = k;
                c.slot = 0;
            }
            next();
            Text("%zu of 8 effects", row.size());
            next();
            edit("Path gain", pathRow.gain, gainFloorDb, gainCeilDb);
        }
        float freeWidth = GetContentRegionAvail().x;
        bool add = !row.empty() && row.size() < 8 && freeWidth > 540;
        if (add)
            freeWidth -= 74;
        float width = std::clamp(std::floor((freeWidth + 10) / std::max(1, int(row.size()))) - 10, 134.f, 282.f);
        float cardHeight = GetContentRegionAvail().y < 650 ? 152.f : 170.f;
        float height = (lanes ? 82.f : cardHeight + 2) +
                       ((width + 10) * row.size() > freeWidth + 10 ? GetStyle().ScrollbarSize : 0);
        BeginChild("cards", {0, height}, 0, ImGuiWindowFlags_HorizontalScrollbar);
        RSR_TUT_TARGET_WINDOW("reaudition.mix.cards");
        for (int i = 0; i < int(row.size()); i++)
        {
            PushID(i);
            if (i)
                SameLine(0, 10);
            card(row[i], k, i, width, lanes, cardHeight);
            PopID();
        }
        if (add)
        {
            SameLine(0, 10);
            auto pos = GetCursorScreenPos();
            if (pick("Add", false, 62, Icon::Plus, lanes ? 80.f : cardHeight))
            {
                c.lane = k;
                sheet = true;
            }
            GetWindowDrawList()->AddRect(pos, GetItemRectMax(), grid, 6);
        }
        if (row.empty())
            ui::drop_zone("empty", "Drop effect here", {0, 66});
        EndChild();
        if (BeginDragDropTarget())
        {
            if (auto p = AcceptDragDropPayload("RVFX"))
            {
                c.lane = k;
                addEffect(*static_cast<const int *>(p->Data));
            }
            if (auto p = AcceptDragDropPayload("RVMOVE"))
            {
                auto ids = static_cast<const int *>(p->Data);
                auto &from = c.paths[ids[0]].fx;
                if (row.size() < 8 || (&from == &row && !GetIO().KeyCtrl))
                {
                    Effect e = from[ids[1]];
                    if (!GetIO().KeyCtrl)
                        from.erase(from.begin() + ids[1]);
                    c.lane = k;
                    c.slot = int(row.size());
                    row.push_back(e);
                }
            }
            EndDragDropTarget();
        }
        PopID();
    }
    auto line = GetCursorScreenPos();
    GetWindowDrawList()->AddLine(line, {line.x + GetContentRegionAvail().x, line.y}, accent(), 1);
    Dummy({1, 1});
    if (inlineTools)
    {
        presetsBar();
        if (!presetTools)
            next();
        if (ui::icon_button("library", Icon::Plus, "Add effect"))
            sheet = true;
        next();
        if (ui::icon_button("newPath", Icon::Layers, "Add path"))
        {
            c.paths.push_back({"Path 2"});
            c.lane = 1;
            c.slot = 0;
            return;
        }
        next();
        toggle("RTPC", curves);
        RSR_TUT_TARGET("reaudition.mix.rtpc");
        if (!presetTools)
            next();
    }
    auto &fx = c.current().fx;
    if (fx.empty())
    {
        if (pick("Open effect library"))
            sheet = true;
        return;
    }
    c.slot = std::clamp(c.slot, 0, int(fx.size()) - 1);
    auto &e = fx[c.slot];
    ui::icon(Icon::Wave, effectColor(e.name), 18);
    next();
    TextUnformatted(e.name.c_str());
    next();
    if (ui::icon_button("delete", Icon::Trash, "Remove effect"))
    {
        fx.erase(fx.begin() + c.slot);
        c.slot = 0;
        return;
    }
    next();
    if (pick(e.swap ? "A/B   B" : "A/B   A", e.swap))
    {
        if (e.name != "EQ")
        {
            if (e.other.empty())
                e.other = e.params;
            e.other.swap(e.params);
        }
        e.swap = !e.swap;
    }
    RSR_TUT_TARGET("reaudition.mix.ab");
    next();
    toggle("Bypass", e.bypass);
    RSR_TUT_TARGET("reaudition.mix.bypass");
    if (e.name == "EQ")
    {
        if (GetContentRegionAvail().x > 828 || !inlineTools)
            next();
        if (pick("Tone", !measured && !cascade))
            measured = cascade = false;
        SetItemTooltip("Tone overview with bandpass shown separately");
        next();
        if (pick("Analytic", !measured && cascade))
        {
            measured = false;
            cascade = true;
        }
        SetItemTooltip("Combined response of all filters");
        next();
        if (pick("Measured", measured))
            measured = true;
        RSR_TUT_TARGET("reaudition.mix.eq_measured");
        next();
        if (pick("Pre", !post))
            post = false;
        next();
        if (pick("Post", post))
            post = true;
        eqPanel(e);
    }
    else
    {
        Text("%s transfer", e.name.c_str());
        plot(e, std::max(224.f, GetContentRegionAvail().y - 135));
        params(e);
    }
}
void params(Effect &e)
{
    using namespace ImGui;
    for (auto &p : e.params)
        edit(p.name, p.value, p.lo, p.hi);
    if (e.name == "Compress" || e.name == "Gate")
    {
        toggle("Side chain", e.side);
    }
    if (e.name == "Waveshaper")
        toggle("Negative", e.negative);
    if (e.name == "Convolver")
    {
        SetNextItemWidth(-1);
        InputTextWithHint("##impulse", "Impulse WAV", &e.impulse);
    }
}
