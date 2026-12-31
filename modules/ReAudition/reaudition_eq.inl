// Full EQ editor. The rack, lane and effect sheet previews retain their own scales.
static constexpr ImU32 eqBlack = IM_COL32(11, 11, 12, 255), eqPanelBg = IM_COL32(14, 14, 16, 255),
                       eqGrid = IM_COL32(28, 28, 32, 255), eqFaint = IM_COL32(95, 91, 83, 255);
static ImU32 eqColor(int i)
{
    constexpr ImU32 palette[] = {IM_COL32(232, 185, 49, 255),  IM_COL32(240, 145, 60, 255),
                                 IM_COL32(226, 102, 92, 255),  IM_COL32(210, 139, 216, 255),
                                 IM_COL32(111, 180, 220, 255), IM_COL32(143, 207, 134, 255)};
    return palette[i % 6];
}

// In the tone overview, map the normalized Miles controls to visual bandwidth.
// A bandpass has a separate passband trace and a shallow cut in the overview.
// The full cascade uses the unmodified processing filters.
struct EqResponse
{
    std::vector<Filter> traces, combined;
    int rate;
    EqResponse(const Effect &fx, int sampleRate, bool full) : rate(sampleRate)
    {
        for (auto b : fx.curve().bands)
        {
            if (!full)
            {
                if (!b.type)
                    b.q = b.q <= .6f ? 2 * b.q : 1.2f + 5 * (b.q - .6f);
                else if (b.type == 3)
                    b.width *= 2.58f;
                else
                    b.q *= .707f / .7f;
            }
            traces.emplace_back(b, rate);
            if (!full && b.type == 3 && fx.curve().bands.size() > 1)
            {
                b.q = b.hz / b.width;
                b.type = 0;
                b.gain = -2.5f;
            }
            combined.emplace_back(b, rate);
        }
    }
    float gain(float hz) const
    {
        float db = 0;
        for (auto &filter : combined)
            db += filter.magnitude(hz, rate);
        return db;
    }
};

// Resolve the selected audio window once for the graph and its insert preview.
// Draw both the smoothed envelope and the instantaneous energy at each bin.
struct EqBin
{
    float envelope, energy;
};
using EqSpectrum = std::vector<EqBin>;
EqSpectrum eqDemo;
EqSpectrum eqSpectrum()
{
    if (!eqDemo.empty() && post && !captureLevels.empty())
        return eqDemo;
    EqSpectrum bins(241);
    const auto &signal = post ? processed : audio;
    if (signal.pcm.empty() || !signal.rate)
        return bins;
    std::array<float, 8192> window{};
    int center = int(std::clamp(cursor, 0.f, signal.length) * signal.rate);
    for (int j = 0; j < int(window.size()); ++j)
    {
        int sample = center + j - 4096;
        if (sample >= 0 && sample < int(signal.pcm.size()))
            window[j] = signal.pcm[sample] * (.5f - .5f * std::cos(j * 6.2831853f / 8192));
    }
    double smoothed = 0;
    for (int i = 0; i < int(bins.size()); ++i)
    {
        float hz = hzAt(float(i) / (bins.size() - 1));
        if (hz > signal.rate * .5f)
            break;
        double coeff = 2 * std::cos(6.28318530718 * hz / signal.rate);
        double a = 0, b = 0;
        for (float value : window)
        {
            double v = value + coeff * a - b;
            b = a;
            a = v;
        }
        double power = (a * a + b * b - coeff * a * b) / (1024.0 * 1024.0);
        smoothed = i ? std::lerp(smoothed, power, .34) : power;
        auto level = [](double energy) {
            float v = 1.135f + .158f * float(std::log10(std::max(1e-8, energy)));
            return std::clamp(v > .64f ? .64f + .5f * (v - .64f) : v, .02f, 1.f);
        };
        bins[i] = {level(smoothed), std::max(.02f, level(std::lerp(smoothed, power, .67)) - .12f)};
    }
    return bins;
}

void eqChart(Effect &fx, ImVec2 p, float w, float h, const EqSpectrum &spectrum, bool mini)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto &bs = fx.curve().bands;
    auto pt = [&](float x, float db) {
        float scale = mini ? 1.125f / 70 : 14.f / 520;
        return ImVec2(p.x + w * x, p.y + std::clamp(h * (.5f - db * scale), 2.f, h - 2));
    };
    float bottom = p.y + h;
    d->AddRectFilled(p, {p.x + w, bottom}, eqBlack, mini ? 4.f : 0.f);
    d->PushClipRect(p, {p.x + w, bottom}, true);
    if (!mini)
    {
        InvisibleButton("plot", {w, h}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);

        for (int f : {50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000})
        {
            float x = std::round(w * xAt(float(f))) + p.x;
            d->AddLine({x, p.y}, {x, bottom}, eqGrid);
            String label = f >= 1000 ? std::to_string(f / 1000) + "k" : std::to_string(f);
            labelAt({std::min(x + 4, p.x + w - CalcTextSize(label.c_str()).x - 2), bottom - 17}, 40, 16, label,
                    eqFaint);
        }
        for (int db = -12; db <= 12; db += 6)
        {
            auto a = pt(0, float(db)), b = pt(1, float(db));
            d->AddLine(a, b, db ? eqGrid : IM_COL32(42, 42, 48, 255));
            labelAt({b.x - 26, b.y - 16}, 26, 16, number(float(db), "%+.0f"), eqFaint);
        }
    }
    std::array<ImVec2, 260> points;
    // Premultiplied layers are quantized separately by the desktop renderer.
    constexpr auto spectrumGold = IM_COL32(211, 159, 53, 255);
    auto flags = d->Flags;
    d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
    for (int layer = 0; layer < (mini ? 1 : 2); ++layer)
    {
        ImVec2 prev;
        for (int i = 0; i < int(spectrum.size()); ++i)
        {
            float v = layer ? spectrum[i].energy : spectrum[i].envelope;
            ImVec2 q(p.x + w * i / (spectrum.size() - 1), bottom - v * h);
            if (i)
                d->AddQuadFilled(prev, q, {q.x, bottom}, {prev.x, bottom},
                                 tint(layer ? IM_COL32(209, 167, 60, 255) : spectrumGold, mini    ? .08f
                                                                                          : layer ? .06f
                                                                                                  : .10f));
            points[i] = q;
            prev = q;
        }
        if (!layer && !mini)
            d->AddPolyline(points.data(), int(spectrum.size()), tint(gold, .25f), 0, .8f);
    }
    EqResponse curve(fx, audioRate(), cascade);
    constexpr int segments = 259;
    if (!mini)
    {
        int i = 0;
        for (auto &filter : curve.traces)
        {
            for (int j = 0; j <= segments; ++j)
            {
                float x = float(j) / segments;
                d->PathLineTo(pt(x, filter.magnitude(hzAt(x), curve.rate)));
            }
            d->PathStroke(tint(eqColor(i++), .55f), 0, 1.f);
        }
    }
    const auto &signal = post ? processed : audio;
    ImVec2 last;
    float zeroY = p.y + h * .5f;
    for (int j = 0; j <= segments; ++j)
    {
        float x = float(j) / segments, hz = hzAt(x);
        float db = fx.bypass ? 0.f : curve.gain(hz);
        if (!mini && measured)
        {
            db = 0;
            if (!signal.spectrum.empty() && signal.length > 0)
            {
                auto &frame = signal.spectrum[std::min(signal.spectrum.size() - 1,
                                                       size_t(cursor / signal.length * signal.spectrum.size()))];
                float index = std::clamp(std::log(hz / 40) / std::log(signal.rate * .48f / 40) * 31, 0.f, 31.f);
                int bin = std::min(30, int(index));
                db = 40 * std::lerp(frame[bin], frame[bin + 1], index - bin) - 20;
            }
        }
        auto q = pt(x, db);
        if (j && !mini)
            d->AddQuadFilled(last, q, {q.x, zeroY}, {last.x, zeroY}, tint(spectrumGold, .10f));
        points[j] = q;
        last = q;
    }
    d->Flags = flags;
    d->AddPolyline(points.data(), segments + 1, mini ? gold : lightGold, 0, mini ? 1.6f : 2.f);
    if (!mini)
    {
        if (measured)
            labelAt({p.x + 6, p.y + 2}, w - 12, 20,
                    signal.pcm.empty() ? "No signal"
                    : post             ? "Post FX"
                                       : "Pre FX",
                    ink);
        auto &io = GetIO();
        ImVec2 handles[12]{};
        for (int i = 0; i < int(bs.size()); ++i)
        {
            auto &b = bs[i];
            auto q = pt(xAt(b.hz), b.type ? 0 : b.gain);
            q.y = std::clamp(q.y, p.y + 12, bottom - 12);
            float anchor = q.x;
            for (int k = 0; k < 25; ++k)
            {
                q.x = std::clamp(anchor + ((k + 1) / 2) * (k % 2 ? 25.f : -25.f), p.x + 12, p.x + w - 12);
                int j = 0;
                while (j < i && std::hypot(handles[j].x - q.x, handles[j].y - q.y) >= 24)
                    ++j;
                if (j == i)
                    break;
            }
            handles[i] = q;
            if (IsItemHovered() && std::hypot(q.x - io.MousePos.x, q.y - io.MousePos.y) < 12)
            {
                if (IsMouseClicked(0) || IsMouseClicked(1) || io.MouseWheel)
                    band = i;
                if (IsMouseClicked(1))
                    b.type = (b.type + 1) % 4;
                b.q = std::clamp(b.q + io.MouseWheel * .04f, .01f, 1.f);
            }
            auto col = eqColor(i);
            if (i == band)
                d->AddCircleFilled(q, 13, tint(col, .4f));
            else
                for (float radius : {17.f, 15.f, 13.f})
                    d->AddCircleFilled(q, radius, IM_COL32(0, 0, 0, 32));
            d->AddCircleFilled(q, 11.5f, eqBlack);
            d->AddCircleFilled(q, 9.5f, col);
            labelAt({q.x - 10, q.y - 10}, 20, 20, std::to_string(i + 1), eqBlack, .5f);
        }
        auto &b = bs[band];
        auto q = handles[band];
        String value = compact(b.hz) + " Hz " + number(b.gain, "%.1f dB") + " Q " + number(b.q);
        float len = CalcTextSize(value.c_str()).x + 10;
        float x = std::clamp(q.x - len / 2 + 6, p.x, std::max(p.x, p.x + w - len));
        float y = q.y + 33 < bottom ? q.y + 12 : q.y - 31;
        if (bs.size() > 6)
            y = p.y + 1;
        d->AddRectFilled({x, y}, {x + len, y + 19}, tint(eqBlack, .85f), 4);
        labelAt({x, y}, len, 19, value, muted, .5f);
        if (IsItemActive() && IsMouseDragging(0))
        {
            b.hz = hzAt(std::clamp((io.MousePos.x - p.x) / w, 0.f, 1.f));
            if (snap)
                b.hz = std::clamp(440 * std::exp2(std::round(12 * std::log2(b.hz / 440)) / 12), 20.f, 24000.f);
            if (!b.type)
            {
                float gain = std::clamp((zeroY - io.MousePos.y) * 520 / (14 * h), gainFloorDb, gainCeilDb);
                b.gain = snap ? std::round(gain) : gain;
            }
        }
    }
    d->PopClipRect();
}

enum class EqDialKind
{
    Parameter,
    Bands,
    Frequency,
    Width,
    Q
};
static bool eqDial(const char *id, ImVec2 p, float w, float &value, float low, float high, ImU32 color,
                   const char *caption, const char *format, EqDialKind kind, float dialOffset = 0, float taper = 1)
{
    using namespace ImGui;
    bool indicator = kind == EqDialKind::Bands;
    bool footer = kind != EqDialKind::Parameter && !indicator;
    bool log = kind == EqDialKind::Frequency || kind == EqDialKind::Width;
    PushID(id);
    SetCursorScreenPos(p);
    InvisibleButton("dial", {w, footer ? 60.f : 56.f});
    bool active = IsItemActive();
    bool released = IsItemDeactivated();
    if (IsItemHovered() && !indicator)
    {
        if (IsMouseDoubleClicked(0))
            OpenPopup("value");
        else if (!active)
            SetTooltip("%s   %.2f", id, value);
    }
    if (!indicator)
        valuePopup(id, value, low, high);
    float u = log ? std::log(value / low) / std::log(high / low) : (value - low) / (high - low);
    if (active && !indicator && IsMouseDragging(0, 0))
    {
        u = std::clamp(u - GetIO().MouseDelta.y * (GetIO().KeyShift ? .001f : .006f), 0.f, 1.f);
        value = log ? low * std::pow(high / low, u) : std::lerp(low, high, u);
    }
    auto d = GetWindowDrawList();
    float r = footer ? 11.5f : 10.f;
    ImVec2 center(p.x + w / 2 + dialOffset, p.y + r + 3);
    float start = 2.3561945f, span = 4.712389f;
    // Display each control on its dial taper. The underlying edit range stays linear
    // for gains and times and logarithmic for frequencies.
    if (kind == EqDialKind::Width)
        u = std::pow((value - low) / (high - low), .465f);
    else if (kind == EqDialKind::Q)
        u = value;
    else if (!footer && !indicator && low == 0 && high > 1)
        u = std::pow(u, .435f);
    else if (!footer && low == 1 && high > 1)
        u = std::pow(u, .53f);
    u = std::pow(std::clamp(u, 0.f, 1.f), taper);
    float angle = start + std::clamp(u, 0.f, 1.f) * span;
    auto arc = [&](float end, ImU32 c) {
        d->PathArcTo(center, r, start, end, 32);
        d->PathStroke(c, 0, 3.2f);
        d->AddCircleFilled({center.x + r * std::cos(start), center.y + r * std::sin(start)}, 1.6f, c);
        d->AddCircleFilled({center.x + r * std::cos(end), center.y + r * std::sin(end)}, 1.65f, c);
    };
    arc(start + span, IM_COL32(38, 38, 43, 255));
    arc(angle, color);
    d->AddCircleFilled(center, r - 5, IM_COL32(27, 27, 31, 255));
    d->AddLine(center, {center.x + (r - 5) * std::cos(angle), center.y + (r - 5) * std::sin(angle)}, ink, 1.7f);
    String text;
    if (kind == EqDialKind::Frequency && value >= 1000)
        text = number(value / 1000, std::fmod(value, 1000.f) == 0 ? "%.0fk Hz" : "%.1fk Hz");
    else
        text = number(value, format);

    float y = p.y + 2 * r + (footer ? 3 : 1);
    if (CalcTextSize(text.c_str()).x > w && text.ends_with(" Hz"))
    {
        text.erase(text.size() - 3, 1);
        if (CalcTextSize(text.c_str()).x > w && value >= 1000)
            text = compact(value) + "Hz";
    }
    // Put the value under the arc when there is space for the UI kit's digits.
    float overhang = std::max(0.f, (w - CalcTextSize(text.c_str()).x - 6) / 2);
    labelAt({p.x + std::clamp(dialOffset, -overhang, overhang), y}, w, 16, text, ink, .5f);

    labelAt({p.x + dialOffset, y + 15}, w, 16, caption, muted, .5f);
    bool typing = IsPopupOpen("value");
    PopID();
    // Keep the editor alive through a drag on a neighboring insert.
    return footer ? active : released && !typing;
}
static void eqSymbol(ImVec2 c, int type, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    auto pt = [&](float x, float y) {
        return ImVec2(c.x + x, c.y + y);
    };
    if (type == 0)
    {
        d->PathLineTo(pt(-6, 2));
        d->PathLineTo(pt(-3, 2));
        d->PathBezierCubicCurveTo(pt(-1.5f, 2), pt(-1.5f, -3), pt(0, -3));
        d->PathBezierCubicCurveTo(pt(1.5f, -3), pt(1.5f, 2), pt(3, 2));
        d->PathLineTo(pt(6, 2));
    }
    else
    {
        if (type != 2)
        {
            d->PathLineTo(pt(-6, 4));
            d->PathBezierCubicCurveTo(pt(-3, 4), pt(-3, -3), pt(0, -3));
        }
        else
        {
            d->PathLineTo(pt(-6, -3));
            d->PathLineTo(pt(0, -3));
        }
        if (type == 1)
            d->PathLineTo(pt(6, -3));
        else
            d->PathBezierCubicCurveTo(pt(3, -3), pt(3, 4), pt(6, 4));
    }
    d->PathStroke(color, 0, 1.4f);
}
void eqBands(Effect &fx, const EqSpectrum &spectrum)
{
    using namespace ImGui;
    auto &bs = fx.curve().bands;
    int n = int(bs.size());
    band = std::clamp(band, 0, n - 1);
    auto p = GetCursorScreenPos();
    float w = GetContentRegionAvail().x;
    int cols = std::min(n, std::max(1, int(w / 148)));
    int rows = (n + cols - 1) / cols;
    cols = (n + rows - 1) / rows;
    float h = std::max(212.f, GetContentRegionAvail().y - 68 * rows - 22);
    float rail = std::min(.39f * w, n * std::clamp(w * .042f, 35.f, 51.f) + 17);
    float plotW = w - rail;
    float header = notes ? 28.f : 14.f;
    float bottom = p.y + h;
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, bottom}, eqPanelBg);
    if (notes)
    {
        for (int i = 1; i <= 9; ++i)
        {
            float x = xAt(16.3516f * std::exp2(float(i))) * plotW;
            labelAt({p.x + x, p.y}, 40, 14, "C" + std::to_string(i), eqFaint);
        }
        d->AddLine({p.x, p.y + 14}, {p.x + plotW, p.y + 14}, eqGrid);
    }
    const char *regions[] = {"SUB", "BASS", "LOW MID", "MID", "HIGH MID", "PRESENCE", "TREBLE"};
    float edge[] = {20, 60, 250, 500, 2000, 4000, 6000, 24000};
    float prev = 0;
    for (int i = 0; i < 7; ++i)
    {
        float x = plotW * xAt(edge[i + 1]);
        // Reserve room for the narrow presence region at the UI kit's font size.
        if (i == 5)
            x = std::min(plotW, std::max(x, prev + CalcTextSize(regions[i]).x + 6));
        labelAt({p.x + prev, p.y + header - 14}, x - prev, 14, regions[i], eqFaint, .5f);
        d->AddLine({p.x + x, p.y + header - 14}, {p.x + x, p.y + header}, eqGrid);
        prev = x;
    }
    ImVec2 plotPos(p.x, p.y + header);
    SetCursorScreenPos(plotPos);
    eqChart(fx, plotPos, plotW, h - header, spectrum, false);
    d->AddLine({p.x + plotW, p.y}, {p.x + plotW, bottom}, eqGrid);
    float step = (rail - 18) / n;
    for (int i = 0; i < n; ++i)
    {
        PushID(i);
        auto &b = bs[i];
        auto color = eqColor(i);
        float x = p.x + plotW + 9 + (i + .5f) * step;
        eqSymbol({x, p.y + 13}, b.type, color);
        float y = p.y + 25, travel = h - 60;
        SetCursorScreenPos({x - step / 2, y});
        InvisibleButton("level", {step, travel});
        bool active = IsItemActive();
        if (active)
        {
            float u = std::clamp((GetIO().MousePos.y - y) / travel, 0.f, 1.f);
            if (b.type)
                b.hz = std::lerp(24000.f, 20.f, u);
            else
                b.gain = std::clamp(u > 5.f / 6 ? -12 - (u - 5.f / 6) * 504 : 36 * (.5f - u), gainFloorDb, gainCeilDb);
            band = i;
        }
        if (IsItemHovered())
            SetTooltip(b.type ? "%.0f Hz" : "%.1f dB", b.type ? b.hz : b.gain);
        float u = b.type         ? (active ? (24000 - b.hz) / 23980 : .5f)
                  : b.gain < -12 ? 5.f / 6 + (-12 - b.gain) / 504
                                 : .5f - b.gain / 36;
        float mid = y + travel * .5f, thumb = y + travel * u;
        d->AddRectFilled({x - 2.5f, y}, {x + 2.5f, y + travel}, IM_COL32(29, 29, 33, 255), 3);
        if (!b.type)
            d->AddRectFilled({x - 2.5f, std::min(mid, thumb)}, {x + 2.5f, std::max(mid, thumb)}, tint(color, .9f), 2);
        d->AddRectFilled({x - 9, thumb - 3.5f}, {x + 9, thumb + 3.5f}, b.type ? IM_COL32(58, 58, 64, 255) : ink, 2);

        labelAt({x - step / 2, bottom - 38}, step, 18, b.type ? "fixed" : number(b.gain, "%+.1f"), color, .5f);

        d->AddCircleFilled({x, bottom - 8}, 8.5f, color);
        labelAt({x - 11, bottom - 19}, 22, 22, std::to_string(i + 1), eqBlack, .5f);
        SetCursorScreenPos({x - step / 2, bottom - 42});
        if (InvisibleButton("select", {step, 42}))
            band = i;
        PopID();
    }
    float cell = w / cols;
    d->AddLine({p.x, bottom}, {p.x + w, bottom}, grid);
    for (int i = 0; i < n; ++i)
    {
        PushID(i);
        auto &b = bs[i];
        auto color = eqColor(i);
        float x = p.x + cell * (i % cols), y = bottom + 68 * (i / cols);
        bool paired = b.type == 0 || b.type == 3;
        const char *name = b.type ? filters[b.type] : "Peak";
        float freqW = std::max(38.f, CalcTextSize(b.hz >= 1000 ? "2.6k Hz" : "420 Hz").x + 5);
        float otherW = b.type == 3 ? CalcTextSize("1800 Hz").x + 5 : 36.f;
        float title = std::min(cell - freqW - (paired ? otherW : 0), CalcTextSize(name).x + (b.type ? 14 : 22));
        title = std::max(1.f, title);
        // The labels and arcs sit on different baselines, so let long titles use
        // the space to the left of the first dial's value.
        float naturalCenter = title + freqW / 2;
        float center = std::clamp(cell * (b.type == 0   ? .39f
                                          : b.type == 2 ? .50f
                                                        : .54f),
                                  naturalCenter - 11, naturalCenter + 5);
        float otherCenter = title + freqW + otherW / 2;
        // Keep the type icon on the label baseline, including Bandpass.
        center = std::max(center, std::min(naturalCenter + 7, CalcTextSize(name).x + 31));
        float separation = std::clamp(cell * (b.type == 3 ? .25f : .23f), 34.f, 44.f);
        float offset = std::clamp(center + separation - otherCenter, -12.f, 0.f);
        float textX = std::clamp(center - 15 - CalcTextSize(name).x, 4.f, 18.f);
        float yDial = y + 7;
        d->AddLine({x, y}, {x, y + 67}, grid);
        SetCursorScreenPos({x, y});
        if (InvisibleButton("label", {title, 67}))
            band = i;
        if (IsItemHovered())
            d->AddRectFilled({x, y}, {x + cell, y + 67}, tint(color, .08f));
        eqSymbol({x + std::max(7.f, textX - 8), y + (textX >= 13 ? 26 : 9)}, b.type, color);
        labelAt({x + textX, y + 17}, center - textX - 10, 18, name, ink);
        labelAt({x + 5, y + 34}, title - 5, 17, "Band " + std::to_string(i + 1), eqFaint);
        SetItemTooltip("Band %d   %s", i + 1, name);
        if (eqDial("Frequency", {x + title, yDial}, freqW, b.hz, 20, 24000, color, "Freq", "%.0f Hz",
                   EqDialKind::Frequency, center - naturalCenter))
            band = i;
        if (paired)
        {
            ImVec2 q(x + title + freqW, yDial);
            if (b.type ? eqDial("Width", q, otherW, b.width, 1, 24000, color, "Width", "%.0f Hz", EqDialKind::Width,
                                offset)
                       : eqDial("Q", q, otherW, b.q, .01f, 1, color, "Q", "%.2f", EqDialKind::Q, offset))
                band = i;
        }
        PopID();
    }
    SetCursorScreenPos({p.x, bottom + 68 * rows - 1});
    Dummy({1, 1});
}

void eqInsert(Effect &fx, int i, float w, float h, const EqSpectrum &spectrum)
{
    using namespace ImGui;
    auto &c = channel();
    auto p = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    bool selectedFx = i == c.slot;
    auto &name = fx.name;
    auto color = name == "Waveshaper" ? eqColor(2)
                 : name == "Compress" ? eqColor(1)
                 : name == "Delay"    ? eqColor(4)
                 : name == "Gate"     ? eqColor(5)
                                      : effectColor(name);
    ImVec2 end(p.x + w, p.y + h);
    d->AddRectFilled(p, end, IM_COL32(19, 19, 21, 255), 6);
    d->AddRectFilled(p, {end.x, p.y + 22}, tint(color, .135f), 6, ImDrawFlags_RoundCornersTop);
    if (selectedFx)
        d->AddRect(p, end, tint(gold, .18f), 6, 0, 4);
    d->AddRect(p, end, selectedFx ? gold : IM_COL32(38, 38, 43, 255), 6);
    BeginChild("insert", {w, h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoBackground);
    d = GetWindowDrawList();
    if (InvisibleButton("enabled", {22, 22}))
        fx.bypass = !fx.bypass;
    d->AddRectFilled({p.x + 6, p.y + 6}, {p.x + 17, p.y + 17}, color, 2);
    if (!fx.bypass)
        ui::draw_icon(d, Icon::Check, {p.x + 11.5f, p.y + 11.5f}, 10, eqBlack);
    SetItemTooltip("Bypass %s", name.c_str());
    SameLine(0, 0);
    if (InvisibleButton("select", {w - 22, 22}))
        c.slot = i;
    if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        int pair[] = {c.lane, i};
        SetDragDropPayload("RVMOVE", pair, sizeof pair);
        EndDragDropSource();
    }
    String title = name == "Compress" ? "Compressor" : name;
    String tag = name == "EQ"           ? std::to_string(fx.curve().bands.size()) + " effects"
                 : name == "Waveshaper" ? "GainBlock"
                                        : name;
    float free = w - 27 - CalcTextSize(title.c_str()).x;
    labelAt({p.x + 19, p.y}, w - 21, 22, title, ink);
    if (free >= CalcTextSize(tag.c_str()).x)
        labelAt({end.x - free - 4, p.y}, free, 22, tag, tint(color, .85f), 1);
    ImVec2 a(p.x + 9, p.y + 26);
    float gw = w - 14, gh = std::max(28.f, h - 84);
    SetCursorScreenPos(a);
    if (name == "EQ")
        eqChart(fx, a, gw, gh, spectrum, true);
    else if (name == "Gate" || name == "Compress" || name == "Waveshaper" || name == "Delay")
    {
        auto point = [&](float x, float y) {
            return ImVec2(a.x + gw * x, a.y + gh * (1 - y));
        };
        auto line = [&](float x, float y, float u, float v) {
            d->AddLine(point(x, y), point(u, v), color, 1.6f);
        };
        d->AddRectFilled(a, point(1, 0), eqBlack, 4);
        float v = fx.params[0].value;
        if (name != "Delay")
            for (float x = 0; x < 1; x += 5 / gw)
                d->AddLine(point(x, x), point(x + 2 / gw, x + 2 / gw), IM_COL32(42, 42, 48, 255));
        if (name == "Gate")
        {
            float x = 1 + v / 108;
            line(0, 0, x, 0);
            line(x, 0, x, x);
            line(x, x, 1, 1);
        }
        else if (name == "Compress")
        {
            float x = std::max(0.f, 1 + v / 45);
            line(0, 0, x, x);
            line(x, x, 1, x + (1 - x) / (1 + .6f * (fx.params[1].value - 1)));
        }
        else if (name == "Delay")
        {
            float dx = std::clamp(v / 750, .04f, 1.f);
            for (int j = 0; .035f + j * dx < 1; ++j)
            {
                float x = .035f + j * dx;
                float level = .89f * std::pow(fx.params[1].value, float(j) * .45f);
                d->AddRectFilled(point(x, level), point(x + .03f, 0), tint(color, j ? .7f : 1.f), 1.5f);
            }
        }
        else
        {
            float y = std::clamp(.8f + .2f * std::log2(std::max(.01f, 2 * fx.params[1].value)), 0.f, 1.f);
            float knee = v + (1 - v) * .4f;
            line(0, 0, v * .7f, y * .68f);
            line(v * .7f, y * .68f, knee, y);
            line(knee, y, 1, y + (1 - y) * .3f);
        }
    }
    else
    {
        BeginChild("preview", {gw, gh});
        plot(fx, gh, true);
        EndChild();
    }
    SetCursorScreenPos(a);
    if (InvisibleButton("graph", {gw, gh}))
        c.slot = i;
    float y = end.y - 56;
    if (name == "EQ")
    {
        float display = float(fx.curve().bands.size());
        eqDial("Bands", {p.x, y}, w, display, 0, 12, color, "Bands", "%.0f", EqDialKind::Bands);
        if (IsItemClicked())
            c.slot = i;
    }
    else
    {
        const bool compressor = name == "Compress", shaper = name == "Waveshaper";
        int count = std::min(int(fx.params.size()), name == "Gate" ? 1 : compressor ? 3 : 2);
        // Keep the original attack and normalized transfer controls available in place.
        auto alternateID = GetID("alternate");
        auto storage = GetStateStorage();
        bool alternate = GetIO().KeyAlt;
        // A drag or numerical edit must keep its binding if Alt changes mid-edit.
        if (IsAnyItemActive() || IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId))
            alternate = storage->GetBool(alternateID, alternate);
        else
            storage->SetBool(alternateID, alternate);
        float slot = (w - 8) / std::max(1, count);
        for (int j = 0; j < count; ++j)
        {
            auto &param = fx.params[j];
            ImVec2 pos(p.x + 4 + slot * j, y);
            bool edited = false;
            if (compressor && j == 2 && !alternate)
            {
                // In the single-path EQ editor, post-chain gain is the make-up stage.
                float &makeup = c.current().gain;
                edited = eqDial("Path gain", pos, slot, makeup, gainFloorDb, gainCeilDb, color, "Make-up", "%+.0f dB",
                                EqDialKind::Parameter, 0, 16);
                SetItemTooltip("Path gain   Alt for Attack");
            }
            else if (shaper && j == 0 && !alternate)
            {
                auto &gain = fx.params[2];
                edited = eqDial(gain.name, pos, slot, gain.value, gain.lo, gain.hi, color, "Mid", "%.0f dB",
                                EqDialKind::Parameter, 0, 2.8f);
                SetItemTooltip("Mid gain   Alt for Midpoint");
            }
            else if (shaper && j == 1 && !alternate)
            {
                float db = 20 * std::log10(std::max(param.value, .00001585f));
                float before = db;
                edited =
                    eqDial("Rail dB", pos, slot, db, -96, 0, color, "Rail", "%.0f dB", EqDialKind::Parameter, 0, 10.7f);
                if (before != db)
                    param.value = db <= -96 ? 0 : std::pow(10.f, db / 20);
                SetItemTooltip("Rail   Alt for linear level");
            }
            else
            {
                String caption = param.name;
                if (auto space = caption.find(' '); space != String::npos)
                    caption.resize(space);
                if (caption == "Threshold")
                    caption = "Thresh";
                if (caption == "Midpoint")
                    caption = "Mid";
                const char *fmt = String(param.name).ends_with("dB")   ? "%.0f dB"
                                  : String(param.name).ends_with("ms") ? "%.0f ms"
                                  : caption == "Ratio"                 ? "%.1f"
                                                                       : "%.2f";
                float taper = caption == "Thresh" ? (compressor ? 2.46f : 1.07f) : 1.f;
                edited = eqDial(param.name, pos, slot, param.value, param.lo, param.hi, color, caption.c_str(), fmt,
                                EqDialKind::Parameter, 0, taper);
            }
            if (edited)
                c.slot = i;
        }
    }
    if (fx.bypass)
        d->AddRectFilled(p, end, tint(eqPanelBg, .5f), 6);
    EndChild();
}

bool eqSelected()
{
    if (mix || tab != 3 || sheet || lanes || curves || presetTools || buses.empty())
        return false;
    auto &c = channel();
    auto &fx = c.current().fx;
    return c.paths.size() == 1 && c.slot >= 0 && c.slot < int(fx.size()) && fx[c.slot].name == "EQ";
}
static void eqIcon(Icon icon, ImVec2 p, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    auto line = [&](float x, float y, float a, float b) {
        d->AddLine({p.x + x, p.y + y}, {p.x + a, p.y + b}, color, 1.3f);
    };
    if (icon == Icon::Refresh)
    {
        line(-5, -1, -5, -3);
        line(-5, -3, 4, -3);
        line(4, -3, 2, -5);
        line(5, 1, 5, 3);
        line(5, 3, -4, 3);
        line(-4, 3, -2, 5);
    }
    else if (icon == Icon::Wave)
    {
        line(-6, 0, -4, 0);
        line(-4, 0, -3, -3);
        line(-3, -3, 0, 3);
        line(0, 3, 2, -5);
        line(2, -5, 4, 0);
        line(4, 0, 6, 0);
    }
    else if (icon == Icon::Sliders)
    {
        for (int i = -1; i <= 1; ++i)
        {
            float x = i * 4.f, y = i == 0 ? -2.f : i < 0 ? 1.f : 3.f;
            line(x, -5, x, 5);
            line(x - 1.6f, y, x + 1.6f, y);
        }
    }
    else if (icon == Icon::Play)
    {
        line(1, -6, -4, 1);
        line(-4, 1, 1, 1);
        line(1, 1, -1, 6);
        line(-1, 6, 4, -1);
        line(4, -1, 0, -1);
        line(0, -1, 1, -6);
    }
    else if (icon == Icon::Jobs)
    {
        d->AddRect({p.x - 5, p.y - 3}, {p.x + 5, p.y + 5}, color, 1);
        line(-5, 0, 5, 0);
        line(-2, -3, -2, -5);
        line(-2, -5, 2, -5);
        line(2, -5, 2, -3);
    }
    else if (icon == Icon::Link)
    {
        for (auto v : {ImVec2(-5, -4), ImVec2(-5, 4), ImVec2(5, 0)})
            d->AddCircle({p.x + v.x, p.y + v.y}, 1.6f, color, 10, 1.3f);
        line(-3, -4, -1, -4);
        line(-3, 4, -1, 4);
        line(-1, -4, 2, 0);
        line(-1, 4, 2, 0);
        line(2, 0, 4, 0);
    }
    else if (icon == Icon::Graph)
    {
        line(-5, -5, -5, 5);
        line(-5, 5, 5, 5);
        d->AddBezierCubic({p.x - 4, p.y + 4}, {p.x - 1, p.y + 4}, {p.x - 2, p.y - 4}, {p.x + 5, p.y - 5}, color, 1.5f);
    }
    else
        ui::draw_icon(d, icon, p, 14, color);
}
static void eqSettingsIcon(ImVec2 p, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    for (float dir : {-1.f, 1.f})
    {
        float y = p.y + 3 * dir, x = p.x - 2 * dir;
        d->AddLine({p.x - 5, y}, {x - 1, y}, color, 1.2f);
        d->AddLine({x + 1, y}, {p.x + 5, y}, color, 1.2f);
        d->AddCircle({x, y}, 1.5f, color, 12, 1.2f);
    }
}
static bool eqLoopButton(bool loopOn)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    bool pressed = InvisibleButton("repeat", {22, 22});
    if (loopOn || IsItemHovered())
        GetWindowDrawList()->AddRectFilled(p, GetItemRectMax(), loopOn ? tint(gold, .15f) : grid, 4);
    eqIcon(Icon::Refresh, {p.x + 11, p.y + 11}, loopOn ? gold : muted);
    SetItemTooltip("Loop");
    return pressed;
}
// Secondary actions occupy the gap between the profile and playback controls.
void eqHeaderExtras()
{
    using namespace ImGui;
    if (!commands && !expandedTransport && !GetIO().KeyAlt && !IsWindowHovered())
        return;
    next();
    if (ui::icon_button("find", Icon::Search, "Find commands", commands))
        commands = !commands;
    next();
    if (ui::icon_button("inspector", Icon::Sliders, "Inspector", studioDetails))
        studioDetails = !studioDetails;
    next();
    if (ui::icon_button("transport panel", Icon::ChevronDown, "Transport and status", expandedTransport))
        expandedTransport = !expandedTransport;
    if (GetContentRegionAvail().x > 442)
    {
        next();
        auto levelPos = GetCursorScreenPos();
        for (int ch = 0; ch < 2; ++ch)
        {
            float y = levelPos.y + 5 + ch * 8;
            float v = std::clamp(meterLevel("", ch), 0.f, 1.f);
            auto d = GetWindowDrawList();
            d->AddRectFilled({levelPos.x, y}, {levelPos.x + 58, y + 5}, trackColor);
            d->AddRectFilledMultiColor({levelPos.x, y}, {levelPos.x + 58 * v, y + 5}, bronze, lightGold, lightGold,
                                       bronze);
        }
        Dummy({58, 22});
    }
}
static bool eqBankButton()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = CalcTextSize("Generate bank").x + 29;
    bool pressed = InvisibleButton("Generate bank", {width, 23});
    auto col = IM_COL32(20, 17, 10, 255);
    GetWindowDrawList()->AddRectFilled({p.x, p.y + 2}, GetItemRectMax(), IsItemHovered() ? lightGold : gold, 4);
    eqIcon(Icon::Jobs, {p.x + 13, p.y + 12}, col);
    labelAt({p.x + 22, p.y + 2}, width - 22, 21, "Generate bank", col);
    return pressed;
}
static bool eqChoice(const char *label, bool on, float width = 0, Icon icon = Icon::None)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float pad = icon == Icon::None ? 0.f : 17.f;
    float w = width ? width : CalcTextSize(label).x + 11 + pad;
    bool clicked = InvisibleButton(label, {w, 18});
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, GetItemRectMax(), on ? gold : IsItemHovered() ? grid : eqBlack, 4);
    if (pad)
        eqIcon(icon, {p.x + 10, p.y + 9}, on ? eqBlack : muted);
    labelAt({p.x + pad, p.y}, w - pad, 18, label, on ? eqBlack : muted, .5f);
    return clicked;
}
static bool eqMenu(const char *id, const String &label, float width, bool bus = false)
{
    using namespace ImGui;
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    bool pressed = InvisibleButton(id, {width, 24});
    d->AddRectFilled(a, GetItemRectMax(), IsItemHovered() ? grid : eqBlack, 4);
    if (bus)
        eqIcon(Icon::Sliders, {a.x + 12, a.y + 12}, muted);
    float pad = bus ? 24.f : 7.f;
    labelAt({a.x + pad, a.y}, width - pad - 17, 24, label, ink);
    ui::draw_icon(d, Icon::ChevronDown, {a.x + width - 10, a.y + 12}, 12, muted);
    SetItemTooltip("%s", label.c_str());
    return pressed;
}
static bool eqTab(const char *label, Icon icon, bool active)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float w = CalcTextSize(label).x + 21;
    bool pressed = InvisibleButton(label, {w, 23});
    if (IsItemHovered())
        GetWindowDrawList()->AddRectFilled(p, GetItemRectMax(), grid, 4);
    auto color = active ? ink : muted;
    if (icon == Icon::Sliders)
        eqSettingsIcon({p.x + 10, p.y + 11}, color);
    else
        eqIcon(icon, {p.x + 10, p.y + 11}, color);
    labelAt({p.x + 20, p.y}, w - 20, 23, label, color);
    return pressed;
}
// The EQ header uses an editable 2-line preset field. The full preset manager
// remains the rack's existing More action.
void eqPresetStrip(ImVec2 p, const String &bus)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto &c = channel();
    auto load = [&](auto it) {
        savedName = presetName = it->first;
        c.paths = it->second;
        c.lane = c.slot = 0;
    };
    constexpr float field = 152;
    d->AddRectFilled({p.x, p.y + 1}, {p.x + field + 111, p.y + 27}, eqBlack, 4);
    auto button = [&](const char *id, float x, Icon icon, const char *tip, bool active = false) {
        ImVec2 a(p.x + x, p.y + 3);
        SetCursorScreenPos(a);
        bool clicked = InvisibleButton(id, {22, 22});
        if (IsItemHovered() || active)
            d->AddRectFilled(a, GetItemRectMax(), active ? tint(gold, .15f) : grid, 3);
        SetItemTooltip("%s", tip);
        ImVec2 center(a.x + 11, a.y + 11);
        auto color = active ? gold : muted;
        if (icon == Icon::Download)
        {
            d->AddRect({center.x - 5, center.y - 5}, {center.x + 5, center.y + 5}, color, 1);
            d->AddRect({center.x - 3, center.y - 5}, {center.x + 1, center.y - 2}, color);
            d->AddRect({center.x - 2, center.y + 1}, {center.x + 3, center.y + 5}, color);
        }
        else if (icon == Icon::Pin)
        {
            for (float dir : {-1.f, 1.f})
            {
                d->AddLine({center.x + dir * 2, center.y - 5}, {center.x + dir, center.y - 2}, color);
                d->AddLine({center.x + dir, center.y - 2}, {center.x + dir * 3, center.y + 1}, color);
            }
            d->AddLine({center.x - 3, center.y + 1}, {center.x + 3, center.y + 1}, color);
            d->AddLine({center.x - 2, center.y - 5}, {center.x + 2, center.y - 5}, color);
            d->AddLine(center, {center.x, center.y + 5}, color);
        }
        else
            ui::draw_icon(d, icon, center, 13, color);
        return clicked;
    };
    if (button("previous", 0, Icon::ChevronLeft, "Previous preset") && !presets.empty())
    {
        auto it = presets.lower_bound(presetName);
        if (it == presets.begin())
            it = presets.end();
        load(--it);
    }
    SetCursorScreenPos({p.x + 22, p.y});
    PushStyleVar(ImGuiStyleVar_FramePadding, {1, 0});
    PushStyleColor(ImGuiCol_FrameBg, eqBlack);
    SetNextItemWidth(field);
    InputTextWithHint("##preset", "Preset", &presetName);
    RSR_TUT_STRING("reaudition.mix.preset_name", &presetName);
    PopStyleColor();
    PopStyleVar();
    if (eqSelected() && !presetName.empty())
    {
        auto group = c.target.empty() ? bus : c.target;
        if (!group.empty() && group.front() >= 'A' && group.front() <= 'Z')
            group.front() += 'a' - 'A';
        String info = presets.contains(presetName) ? "user, " : "";
        if (!group.empty())
            info += group + ", ";
        info += std::to_string(c.current().fx[c.slot].curve().bands.size()) + " bands";
        labelAt({p.x + 23, p.y + 13}, field, 14, info, eqFaint);
    }
    if (button("next", field + 22, Icon::ChevronRight, "Next preset") && !presets.empty())
    {
        auto it = presets.upper_bound(presetName);
        load(it == presets.end() ? presets.begin() : it);
    }
    BeginDisabled(presetName.empty());
    if (button("pin", field + 44, Icon::Pin, "Favourite", favourites.contains(presetName)) &&
        !favourites.erase(presetName))
        favourites.insert(presetName);
    if (button("save", field + 66, Icon::Download, "Save"))
    {
        presets[savedName = presetName] = c.paths;
        saveStudio();
    }
    EndDisabled();
    if (button("more", field + 88, Icon::More, "Preset options"))
        presetTools = true;
}

void eqEditor()
{
    using namespace ImGui;
    auto &c = channel();
    auto &row = c.current().fx;
    auto spectrum = eqSpectrum();
    float w = GetContentRegionAvail().x;
    float height = std::clamp(std::round(GetContentRegionAvail().y * .204f), 128.f, 194.f);
    float gap = std::round(std::clamp(w / 45, 18.f, 26.f));
    float addWidth = std::round(std::clamp(w * .075f, 60.f, 90.f));
    float fixed = 24 + gap * float(row.size() - 1) + (row.size() < 8 ? addWidth + gap : 0);
    auto weight = [](const Effect &fx) {
        return fx.name == "Gate" ? 150.f : fx.name == "Compress" ? 230.f : 190.f;
    };
    float total = 0;
    for (auto &fx : row)
        total += weight(fx);
    float scale = std::clamp((w - fixed) / total, .79f, 1.28f);
    // Borrow space from the connectors for a long native tag.
    auto inset = [&](const Effect &effect) {
        if (effect.name != "Waveshaper")
            return 0.f;
        float required = CalcTextSize("Waveshaper").x + CalcTextSize("GainBlock").x + 27;
        return std::clamp(std::ceil((required - std::round(weight(effect) * scale)) * .5f), 0.f, (gap - 6) / 2);
    };
    float rackH = height + 11 + (scale * total + fixed > w + 1 ? GetStyle().ScrollbarSize : 0);
    BeginChild("eq inserts", {w, rackH}, 0, ImGuiWindowFlags_HorizontalScrollbar);
    RSR_TUT_TARGET_WINDOW("reaudition.mix.cards");
    float x = 12;
    for (int i = 0; i < int(row.size()); ++i)
    {
        PushID(i);
        float width = std::round(weight(row[i]) * scale);
        float side = inset(row[i]);
        SetCursorPos({x - side, 7});
        eqInsert(row[i], i, width + 2 * side, height, spectrum);
        x += width + gap;
        float nextSide = i + 1 < int(row.size()) ? inset(row[i + 1]) : 0.f;
        float center = x - (gap + nextSide - side) / 2;
        ui::draw_icon(GetWindowDrawList(), Icon::ChevronRight,
                      {GetWindowPos().x + center - GetScrollX(), GetWindowPos().y + height / 2 + 6}, 12,
                      IM_COL32(58, 58, 64, 255));
        PopID();
    }
    if (row.size() < 8)
    {
        SetCursorPos({x, 7});
        auto p = GetCursorScreenPos();
        if (InvisibleButton("Add", {addWidth, height}))
            sheet = true;
        auto d = GetWindowDrawList();
        auto stroke = IsItemHovered() ? gold : IM_COL32(44, 44, 49, 255);
        for (float u = 5; u < addWidth - 4; u += 5)
        {
            d->AddLine({p.x + u, p.y}, {p.x + u + 3, p.y}, stroke);
            d->AddLine({p.x + u, p.y + height}, {p.x + u + 3, p.y + height}, stroke);
        }
        for (float v = 4; v < height - 4; v += 5)
        {
            d->AddLine({p.x, p.y + v}, {p.x, p.y + v + 3}, stroke);
            d->AddLine({p.x + addWidth, p.y + v}, {p.x + addWidth, p.y + v + 3}, stroke);
        }
        ui::draw_icon(d, Icon::Plus, {p.x + addWidth / 2, p.y + height / 2 - 8}, 16, muted);
        labelAt({p.x, p.y + height / 2 + 3}, addWidth, 20, "Add", muted, .5f);
    }
    EndChild();
    if (BeginDragDropTarget())
    {
        if (auto payload = AcceptDragDropPayload("RVFX"))
            addEffect(*static_cast<const int *>(payload->Data));
        if (auto payload = AcceptDragDropPayload("RVMOVE"))
        {
            auto ids = static_cast<const int *>(payload->Data);
            if (ids[0] == c.lane && ids[1] >= 0 && ids[1] < int(row.size()) && (row.size() < 8 || !GetIO().KeyCtrl))
            {
                Effect moved = row[ids[1]];
                if (!GetIO().KeyCtrl)
                    row.erase(row.begin() + ids[1]);
                c.slot = int(row.size());
                row.push_back(moved);
            }
        }
        EndDragDropTarget();
    }
    if (!eqSelected())
        return;
    auto p = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    auto &key = levels()[busIndex].first;
    eqSymbol({p.x + 12, p.y + 14}, 0, gold);
    labelAt({p.x + 24, p.y}, 72, 27, (key.empty() ? String("Master") : key) + " EQ", ink);
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {1, 0});
    eqPresetStrip({p.x + 103, p.y}, key);
    d->AddLine(p, {p.x + w, p.y}, gold, 1.5f);
    if (!eqSelected())
    {
        PopStyleVar();
        return;
    }
    auto &fx = c.current().fx[c.slot];
    float right = CalcTextSize("Analytic").x + CalcTextSize("Measured").x + CalcTextSize("Pre").x +
                  CalcTextSize("Post").x + CalcTextSize("A/B").x + CalcTextSize("Bypass").x + 173;
    auto tools = GetItemRectMax();
    if (IsMouseHoveringRect({tools.x - 26, p.y}, {p.x + w - right, p.y + 27}) || GetIO().KeyAlt)
    {
        SameLine(0, 3);
        if (ui::icon_button("newPath", Icon::Layers, "Add path"))
        {
            c.paths.push_back({"Path 2"});
            c.lane = 1;
            c.slot = 0;
            PopStyleVar();
            return;
        }
        next();
        if (ui::icon_button("RTPC", Icon::Graph, "Game parameters"))
            curves = true;
        next();
        if (ui::icon_button("delete", Icon::Trash, "Remove effect"))
        {
            c.current().fx.erase(c.current().fx.begin() + c.slot);
            c.slot = 0;
            PopStyleVar();
            return;
        }
    }
    SetCursorScreenPos({p.x + w - right, p.y + 5});
    if (eqChoice("Analytic", !measured))
    {
        if (!measured)
            cascade = !cascade;
        measured = false;
    }
    SetItemTooltip("%s. Click to switch. Right-click for modes.", cascade ? "Full cascade" : "Tone overview");
    if (!measured && cascade)
    {
        auto edge = GetItemRectMax();
        d->AddLine({GetItemRectMin().x + 3, edge.y - 3}, {edge.x - 3, edge.y - 3}, eqBlack, 1);
    }
    if (BeginPopupContextItem("analysis"))
    {
        if (Selectable("Tone", !cascade))
            cascade = measured = false;
        if (Selectable("Analytic (full cascade)", cascade))
        {
            cascade = true;
            measured = false;
        }
        EndPopup();
    }
    next();
    if (eqChoice("Measured", measured))
        measured = true;
    RSR_TUT_TARGET("reaudition.mix.eq_measured");
    SameLine(0, 13);
    if (eqChoice("Pre", !post))
        post = false;
    next();
    if (eqChoice("Post", post))
        post = true;
    SameLine(0, 9);
    if (pick("A/B", fx.swap, 0, Icon::Eye, 22))
        fx.swap = !fx.swap;
    RSR_TUT_TARGET("reaudition.mix.ab");
    SameLine(0, 2);
    if (pick("Bypass", fx.bypass, 0, Icon::Close, 22))
        fx.bypass = !fx.bypass;
    RSR_TUT_TARGET("reaudition.mix.bypass");
    SameLine(0, 2);
    if (ui::icon_button("library", Icon::Plus, "Add effect   Right-click to add a band"))
        sheet = true;
    if (IsItemClicked(ImGuiMouseButton_Right) && fx.curve().bands.size() < 12)
    {
        fx.curve().bands.push_back({});
        band = int(fx.curve().bands.size()) - 1;
    }
    SetCursorScreenPos({p.x, p.y + 28});
    RSR_TUT_TARGET_RECT("reaudition.mix.eq_graph", ImVec2(p.x, p.y + 28),
                        ImVec2(p.x + w, GetWindowPos().y + GetWindowHeight()));
    RSR_TUT_TARGET_RECT("reaudition.mix.eq_rows", ImVec2(p.x, p.y + 28),
                        ImVec2(p.x + w, GetWindowPos().y + GetWindowHeight()));
    eqBands(fx, spectrum);
    PopStyleVar();
}
void eqHints(ImVec2 p, float w)
{
    auto d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + w, p.y + 21}, eqPanelBg);
    d->AddLine(p, {p.x + w, p.y}, grid);
    float x = p.x + 8;
    auto hint = [&](const char *shortcut, const char *description) {
        float keyWidth = ImGui::CalcTextSize(shortcut).x + 8;
        d->AddRect({x, p.y + 2}, {x + keyWidth, p.y + 20}, grid, 3);
        labelAt({x, p.y + 2}, keyWidth, 18, shortcut, ink, .5f);
        x += keyWidth + 4;
        labelAt({x, p.y + 2}, 120, 18, description, muted);
        x += ImGui::CalcTextSize(description).x + 14;
    };
    hint("Drag", "Freq and gain");
    hint("Wheel", "Q");
    hint("Dbl-click", "Type value");
    hint("Right-click", "Band type");
    if (busIndex < 0 || busIndex >= int(levels().size()))
        return;
    auto &key = levels()[busIndex].first;
    labelAt({x, p.y + 2}, w - (x - p.x) - 8, 18, (key.empty() ? String("Master") : key) + " DSP", muted, 1);
}
bool wideEq = false;
// The wide EQ inspector shares the original routing and master controls.
bool eqInspector(Effect &fx)
{
    using namespace ImGui;
    auto &bs = fx.curve().bands;
    band = std::clamp(band, 0, int(bs.size()) - 1);
    auto p = GetCursorScreenPos();
    float width = GetContentRegionAvail().x, height = GetContentRegionAvail().y;
    auto d = GetWindowDrawList();
    d->AddRectFilled(p, {p.x + 33, p.y + height}, eqBlack);
    Icon icons[] = {Icon::Sliders, Icon::Graph, Icon::Link, Icon::Target, Icon::Wave, Icon::Sun, Icon::Jobs};
    const char *titles[] = {
        "Properties", "Game parameters", "Routing and master", "Positioning", "Conversion", "Band options", "Bank"};
    for (int i = 0; i < 7; ++i)
    {
        SetCursorScreenPos({p.x + 3, p.y + 3 + i * 24});
        auto pos = GetCursorScreenPos();
        bool click = InvisibleButton(titles[i], {27, 23});
        if (inspector == i || IsItemHovered())
            d->AddRectFilled(pos, GetItemRectMax(), IM_COL32(17, 17, 19, 255), 4);
        if (i == 0)
            eqSettingsIcon({pos.x + 13, pos.y + 11}, inspector == i ? gold : muted);
        else if (i == 1 || i == 2 || i == 4 || i == 6)
            eqIcon(icons[i], {pos.x + 13, pos.y + 11}, inspector == i ? gold : muted);
        else
            ui::draw_icon(d, icons[i], {pos.x + 13, pos.y + 11}, 15, inspector == i ? gold : muted);
        SetItemTooltip("%s", titles[i]);
        if (click)
        {
            if (i == 1)
                curves = true;
            else if (i == 6)
                drawer = Drawer::Banks;
            else
                inspector = i;
        }
    }
    p.x += 46;
    width -= 59;
    SetCursorScreenPos(p);
    if (inspector == 2)
    {
        SetNextItemOpen(true, ImGuiCond_Once);
        return false;
    }
    BeginChild("Band properties", {width, height}, 0, ImGuiWindowFlags_NoBackground);
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {2, 0});
    auto &b = bs[band];
    auto row = [&](const char *name) {
        auto a = GetCursorScreenPos();
        labelAt(a, 85, 23, name, muted);
        SetCursorScreenPos({a.x + 90, a.y + 2});
    };
    auto endRow = [&](float y) {
        SetCursorScreenPos({p.x, y + 23});
    };
    labelAt(p, 100, 23, "BAND " + std::to_string(band + 1), muted);
    String type = filters[b.type];
    float chip = CalcTextSize(type.c_str()).x + 15;
    d = GetWindowDrawList();
    d->AddRectFilled({p.x + width - chip, p.y + 3}, {p.x + width, p.y + 20}, tint(gold, .15f), 10);
    labelAt({p.x + width - chip, p.y + 3}, chip, 17, type, gold, .5f);
    endRow(p.y);
    if (inspector == 0)
    {
        float y = GetCursorScreenPos().y;
        row("Type");
        constexpr int types[] = {0, 2, 1, 3};
        for (int i : types)
        {
            PushID(i);
            if (i)
                SameLine(0, 0);
            auto a = GetCursorScreenPos();
            if (InvisibleButton("type", {29, 18}))
                b.type = i;
            d->AddRectFilled(a, GetItemRectMax(), b.type == i ? gold : IsItemHovered() ? grid : eqBlack, 4);
            eqSymbol({a.x + 14, a.y + 9}, i, b.type == i ? eqBlack : muted);
            SetItemTooltip("%s", filters[i]);
            PopID();
        }
        endRow(y);
        auto slider = [&](const char *label, float &v, float lo, float hi, const char *fmt, bool log = false) {
            PushID(label);
            float top = GetCursorScreenPos().y;
            row(label);
            auto a = GetCursorScreenPos();
            float span = width - 150;
            InvisibleButton("slider", {span, 18});
            // Give the useful gain range most of the travel while retaining the -96 dB floor.
            bool gain = lo == gainFloorDb;
            float u = log    ? std::log(v / lo) / std::log(hi / lo)
                      : gain ? (v < -12 ? (v + 96) * .36f / 84 : .36f + (v + 12) / 37.5f)
                             : (v - lo) / (hi - lo);
            if (IsItemActive())
            {
                u = std::clamp((GetIO().MousePos.x - a.x) / span, 0.f, 1.f);
                v = log    ? lo * std::pow(hi / lo, u)
                    : gain ? (u < .36f ? -96 + 84 * u / .36f : -12 + 37.5f * (u - .36f))
                           : std::lerp(lo, hi, u);
            }
            ImVec2 handle(a.x + span * u, a.y + 9);
            d->AddLine({a.x, a.y + 9}, {a.x + span, a.y + 9}, IM_COL32(38, 38, 43, 255), 3);
            d->AddLine({a.x, a.y + 9}, handle, gold, 3);
            d->AddCircleFilled(handle, 6, gold);
            d->AddCircleFilled(handle, 4.5f, ink);
            SameLine(0, 6);
            SetNextItemWidth(55);
            PushStyleColor(ImGuiCol_FrameBg, ImU32(0));
            auto valuePos = GetCursorScreenPos();
            bool entering = TempInputIsActive(GetID("##value"));
            PushStyleColor(ImGuiCol_Text, entering ? ink : ImU32(0));
            DragFloat("##value", &v, (hi - lo) / 600, lo, hi, fmt, ImGuiSliderFlags_AlwaysClamp);
            PopStyleColor();
            if (!entering)
                labelAt(valuePos, 55, 18, number(v, fmt), ink, 1);
            PopStyleColor();
            endRow(top);
            PopID();
        };
        slider("Center", b.hz, 20, 24000, "%.0f Hz", true);
        slider("Gain", b.gain, gainFloorDb, gainCeilDb, "%.1f dB");
        slider("Q", b.q, .01f, 1, "%.2f");
        if (b.type == 3)
            slider("Width", b.width, 1, 24000, "%.0f Hz", true);
        y = GetCursorScreenPos().y;
        row("Snap");
        if (eqChoice("Off", !snap))
            snap = false;
        next();
        if (eqChoice("Notes", snap))
            snap = true;
        endRow(y);
        auto a = GetCursorScreenPos();
        if (notes)
        {
            const char *hint = "Drag: center and gain   Wheel: Q   Double-click: type";
            float textWidth = width - 35;
            float size = CalcTextSize(hint, nullptr, false, textWidth).y + 6;
            d->AddRectFilled({a.x, a.y + 5}, {a.x + width, a.y + 5 + size}, eqBlack, 6);
            eqSettingsIcon({a.x + 15, a.y + 16}, muted);
            d->AddText(GetFont(), GetFontSize(), {a.x + 28, a.y + 8}, muted, hint, nullptr, textWidth);
            SetCursorScreenPos({a.x, a.y + size + 8});
        }
        auto storage = GetStateStorage();
        auto id = GetID("parameters");
        bool open = storage->GetBool(id, true);
        ui::push_font_semibold();
        auto title = GetCursorScreenPos();
        if (InvisibleButton("Miles parameters", {width, 23}))
            storage->SetBool(id, !open);
        ui::draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {title.x + 6, title.y + 12}, 12,
                      IsItemHovered() ? gold : muted);
        labelAt({title.x + 18, title.y}, width - 18, 23, "Miles parameters", ink);
        ui::pop_font();
        if (open)
        {
            auto parameterRow = [&](const char *label, const String &value) {
                auto q = GetCursorScreenPos();
                labelAt(q, 85, 21, label, muted);
                labelAt({q.x + 90, q.y}, width - 90, 21, value, ink);
                Dummy({width, 21});
            };
            parameterRow("Center", number(b.hz, "%.0f") + " Hz   (20 to 24000)");
            parameterRow("Gain", number(b.gain, "%.1f") + " dB   (-96 to 12)");
            parameterRow("Q", number(b.q) + "   (0.01 to 1)");
            if (b.type == 3)
                parameterRow("Width", number(b.width, "%.0f") + " Hz   (1 to 24000)");
        }
    }
    else if (inspector == 3)
    {
        toggle("3D emitter", emitter);
        edit("Distance", distance, 0, 1000);
    }
    else if (inspector == 4)
    {
        toggle("Normalize", normalize);
        InputText("Format", &formatName);
    }
    else
    {
        if (pick("Add band", false, 0, Icon::Plus) && bs.size() < 12)
        {
            bs.push_back({});
            band = int(bs.size()) - 1;
        }
        if (pick("Remove band", false, 0, Icon::Minus) && bs.size() > 1)
        {
            bs.erase(bs.begin() + band);
            band = 0;
        }
        toggle("Labels", notes);
        if (pick("Tone", !measured && !cascade))
            measured = cascade = false;
        if (pick("Analytic", !measured && cascade))
        {
            measured = false;
            cascade = true;
        }
        if (pick("Measured", measured))
            measured = true;
    }
    PopStyleVar();
    EndChild();
    return true;
}
void eqBusBrowser()
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = GetContentRegionAvail().x;
    auto d = GetWindowDrawList();
    const char *names[] = {"Audio", "Events", "Buses", "Library"};
    Icon icons[] = {Icon::Wave, Icon::Play, Icon::Sliders, Icon::Jobs};
    float total = 0;
    for (auto label : names)
        total += CalcTextSize(label).x;
    const float room = (width - 10 - total) / 4; // the icons go first when the names need the width
    SetCursorScreenPos({p.x + 5, p.y + 4});
    for (int i = 0; i < 4; ++i)
    {
        if (i)
            SameLine(0, 0);
        if (eqChoice(names[i], i == left, std::max(1.f, CalcTextSize(names[i]).x + room), room > 17 ? icons[i] : Icon::None))
        {
            left = i;
            search.clear();
        }
    }
    SetCursorScreenPos({p.x + 9, p.y + 28});
    PushStyleVar(ImGuiStyleVar_FramePadding, {23, 1});
    bool add = IsMouseHoveringRect({p.x, p.y + 31}, {p.x + width, p.y + 62});
    SetNextItemWidth(width - (add ? 44 : 18));
    InputTextWithHint("##filter", "Filter", &search);
    PopStyleVar();
    if (add)
    {
        SameLine(0, 3);
        if (ui::icon_button("add", Icon::Plus, "Add effect"))
            sheet = true;
    }
    ui::draw_icon(d, Icon::Search, {p.x + 20, p.y + 37}, 14, muted);
    SetCursorScreenPos({p.x, p.y + 53});
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    // Group sends below their destination. Keep the original indices for selection.
    std::map<String, std::vector<int>> children;
    for (int i = 0; i < int(buses.size()); ++i)
    {
        const auto &key = buses[i].first;
        if (!key.empty())
            children[channels[key].target].push_back(i);
    }
    std::vector<bool> visited(buses.size());
    auto drawRow = [&](auto &self, int i, int depth, bool visible) -> void {
        if (visited[i])
            return;
        visited[i] = true;
        auto &key = buses[i].first;
        auto &group = children[key];
        String title = key.empty() ? "Master" : key;
        if (visible && (search.empty() || matches(title, search)))
        {
            PushID(i);
            auto a = GetCursorScreenPos();
            float pad = 8 + std::min(depth, 4) * 13.f;
            bool branch = !group.empty();
            auto storage = GetStateStorage();
            auto id = GetID("open");
            bool open = key.empty() ? tree : storage->GetBool(id, true);
            if (InvisibleButton("bus", {width, 20.5f}))
            {
                if (branch && GetIO().MousePos.x < a.x + pad + 17)
                {
                    if (key.empty())
                        tree = !tree;
                    else
                        storage->SetBool(id, !open);
                }
                else
                    busIndex = i;
            }
            if (i == busIndex || IsItemHovered())
                d->AddRectFilled(a, GetItemRectMax(), i == busIndex ? tint(gold, .15f) : grid);
            if (i == busIndex)
                d->AddRectFilled(a, {a.x + 2, a.y + 20.5f}, gold);
            if (branch)
                ui::draw_icon(d, open ? Icon::ChevronDown : Icon::ChevronRight, {a.x + pad + 5, a.y + 10}, 11, eqFaint);
            eqIcon(Icon::Sliders, {a.x + pad + 22, a.y + 10}, i == busIndex ? gold : muted);
            int count = 0;
            for (auto &path : channels[key].paths)
                count += int(path.fx.size());
            String badge = count ? std::to_string(count) + (count == 1 ? " effect" : " effects") : "";
            auto &inserts = channels[key].current().fx;
            if (count == 1 && inserts.size() == 1 &&
                (key.find(inserts.front().name) != String::npos ||
                 (inserts.front().name == "Lowpass" && key.ends_with("LPF"))))
                badge = inserts.front().name;
            float labelW = width - pad - 43 - CalcTextSize(badge.c_str()).x;
            labelAt({a.x + pad + 34, a.y}, labelW, 20, title, ink);
            labelAt(a, width - 7, 20, badge, eqFaint, 1);
            if (CalcTextSize(title.c_str()).x > labelW)
                SetItemTooltip("%s", title.c_str());
            PopID();
            if (!open && search.empty())
                visible = false;
        }
        for (int child : group)
            self(self, child, depth + 1, visible);
    };
    for (int i = 0; i < int(buses.size()); ++i)
        if (buses[i].first.empty())
            drawRow(drawRow, i, 0, true);
    // Keep unrouted or cyclic send groups accessible.
    for (int i = 0; i < int(buses.size()); ++i)
        if (!visited[i])
            drawRow(drawRow, i, 1, true);
    PopStyleVar();
}
