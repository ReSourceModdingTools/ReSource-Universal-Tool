// The Mix tab has its own strip geometry. Studio's folded console uses consoleStrips.
static constexpr ImU32 mixPanel = IM_COL32(17, 17, 19, 255), mixRaised = IM_COL32(26, 26, 29, 255),
                       mixFaint = IM_COL32(95, 91, 83, 255), mixOrange = IM_COL32(240, 145, 60, 255);
static String mixTitle(const String &key)
{
    return key.empty() ? "Master" : key;
}
static String mixEffect(const String &name)
{
    if (name == "Compress")
        return "Compressor";
    if (name == "Lowpass")
        return "Low-pass";
    if (name == "Highpass")
        return "High-pass";
    return name;
}
static bool mixButton(ImVec2 a, float w, float h, const char *id, const String &text, ImU32 bg = 0, ImU32 fg = ink,
                      float align = .5f, float radius = 4)
{
    using namespace ImGui;
    SetCursorScreenPos(a);
    bool pressed = InvisibleButton(id, {std::max(w, 1.f), h});
    auto color = IsItemHovered() ? ui::tok().hover : bg;
    if (IsItemHovered() && (fg == mixPlot || fg == dark))
        fg = ink;
    if (color)
        GetWindowDrawList()->AddRectFilled(a, GetItemRectMax(), color, radius);
    if (!text.empty())
    {
        labelAt({a.x + 4, a.y}, w - 8, h, text, fg, align);
        if (CalcTextSize(text.c_str()).x > w - 8)
            SetItemTooltip("%s", text.c_str());
    }
    return pressed;
}
void mixOpen(bool add = false)
{
    sheet = add;
    mix = false;
    curves = false;
    tab = 3;
}
void mixOptions(ImVec2 p)
{
    using namespace ImGui;
    SetCursorScreenPos(p);
    if ((IsMouseHoveringRect({p.x - 64, p.y - 6}, {p.x + 95, p.y + 31}) || GetIO().NavVisible) &&
        ui::icon_button("mix options", Icon::More, "Mixer options"))
        OpenPopup("options");
    if (BeginPopup("options"))
    {
        if (liveMode)
            Dummy({264, 1});
        MenuItem("Browser", nullptr, &mixTree);
        MenuItem("Inspector", nullptr, &mixDetails);
        MenuItem(shelf ? "Open console" : "Collapse to shelf", nullptr, &shelf);
        if (MenuItem("Event actions"))
        {
            mix = false;
            tab = 0;
        }
        MenuItem("Console only", nullptr, &consoleOnly);
        MenuItem("Expand meters", nullptr, &expanded);
        if (MenuItem("Game parameters"))
        {
            mixOpen();
            curves = true;
        }
        MenuItem("Live Apex", nullptr, &liveMode);
        if (liveMode)
        {
            TextDisabled("Not connected");
            edit("Room", room, 0, 1);
            edit("Occlusion", live, 0, 1);
        }
        if (MenuItem("Edit chain"))
            mixOpen();
        if (MenuItem("Add effect"))
            mixOpen(true);
        MenuItem("Cards", nullptr, &mixCards);
        MenuItem("Parallel lanes", nullptr, &lanes);
        EndPopup();
    }
}
void mixTrim(Channel &c, int index)
{
    using namespace ImGui;
    if (BeginPopup("trim"))
    {
        Dummy({270, 1});
        if (!levels()[index].first.empty())
            InputText("Send bus", &c.target);
        edit("Route gain", c.route, gainFloorDb, gainCeilDb, "%.1f dB");
        edit("Send", c.send, gainFloorDb, gainCeilDb, "%.1f dB");
        edit("Pan", c.pan, -1, 1);
        edit("Path gain", c.current().gain, gainFloorDb, gainCeilDb, "%.1f dB");
        if (pick("DSP"))
        {
            busIndex = index;
            mixOpen();
        }
        EndPopup();
    }
}
// Optional per-bus peak hold and dB readings from the offscreen audition.
std::map<String, float> mixCaptureHold, mixCaptureDb;
std::map<String, String> mixCaptureRoutes;
std::vector<ImVec2> mixCaptureTransfer;
String mixCaptureTransferName;
std::vector<String> mixParameterOrder;
float mixCaptureLive = -1;
// The console and the output monitor have independent peak holds in the offscreen audition.
std::map<String, std::array<float, 3>> mixCaptureStrips;
void mixMeter(ImVec2 p, float h, const String &key, float bar, bool hold, bool strip = false)
{
    auto d = ImGui::GetWindowDrawList();
    auto reading = strip ? mixCaptureStrips.find(key) : mixCaptureStrips.end();
    float high = 0;
    for (int ch = 0; ch < 2; ++ch)
    {
        float v = reading != mixCaptureStrips.end() ? reading->second[ch] : meterLevel(key, ch);
        v = std::clamp(v, 0.f, 1.f);
        high = std::max(high, v);
        float x = std::round(p.x) + (bar + 2) * ch, top = std::round(p.y + h * (1 - v));
        d->AddRectFilled({x, p.y}, {x + bar, p.y + h}, IM_COL32(27, 27, 30, 255), 2);
        if (v <= 0)
            continue;
        d->PushClipRect({x, top}, {x + bar, p.y + h}, true);
        auto shade = [&](float t, float b, ImU32 from, ImU32 to) {
            d->AddRectFilledMultiColor({x, p.y + h * t}, {x + bar, p.y + h * b}, from, from, to, to);
        };
        shade(0, .15f, red, lightGold);
        shade(.15f, .4f, lightGold, gold);
        shade(.4f, 1, gold, bronze);
        d->PopClipRect();
    }
    if (hold && high > 0)
    {
        if (reading != mixCaptureStrips.end())
            high = reading->second[2];
        else if (auto it = mixCaptureHold.find(key); it != mixCaptureHold.end())
            high = it->second;
        float y = std::round(p.y + h * (1 - high));
        for (int ch = 0; ch < 2; ++ch)
        {
            float x = std::round(p.x) + (bar + 2) * ch;
            d->AddRectFilled({x, y - 2}, {x + bar, y}, lightGold);
        }
    }
}
void mixStrips(float w, float h, bool rackView)
{
    using namespace ImGui;
    int count = int(levels().size());
    float stride = std::max(rackView ? 90.f : 66.f, w / std::clamp(count, 1, rackView || lanes ? 6 : 12));
    bool scroll = count * stride > w + .5f;
    auto origin = GetCursorScreenPos();
    bool showScroll = scroll && IsMouseHoveringRect(origin, {origin.x + w, origin.y + h});
    SetNextWindowContentSize({scroll ? count * stride : w, h - (scroll ? GetStyle().ScrollbarSize : 0.f)});
    BeginChild("bus strips", {w, h}, 0,
               showScroll ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar);
    RSR_TUT_TARGET_WINDOW("reaudition.mix.strips");
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    // Keep the 5 insert slots above a common fader baseline, even on a short console.
    float height = h - (scroll && rackView ? 5 : 0);
    float sy = height / (rackView ? 465.f : 399.f);
    float slot = std::max(15.f, 23 * sy);
    float routeTop = std::round(std::max(20.f, 31 * sy));
    float routeH = std::round(std::max(17.f, 22 * sy));
    float insertsTop = routeTop + routeH + std::round(7 * sy);
    float barTop = rackView ? std::max(insertsTop + 5 * slot + 1, 186 * sy) : std::max(22.f, 29 * sy);
    float barHeight = rackView ? std::max(38.f, height - barTop - std::max(41.f, 59 * sy)) : 230 * sy;
    float sx = std::clamp(stride / (rackView ? 118 : 100), .75f, 1.f);
    float meterW = std::round(7 * sx), thumbW = std::round(12 * sx), thumbH = std::round(6 * sx);
    constexpr ImU32 colors[] = {gold,
                                mixOrange,
                                IM_COL32(111, 180, 220, 255),
                                IM_COL32(143, 207, 134, 255),
                                IM_COL32(210, 139, 216, 255),
                                IM_COL32(232, 185, 49, 255)};
    constexpr ImU32 faintLabel = IM_COL32(95, 91, 83, 255), chip = IM_COL32(24, 24, 27, 255);
    for (int i = 0; i < count; ++i)
    {
        float x = a.x + stride * i, center = x + stride / 2;
        if (stride * (i + 1) < GetScrollX() || stride * i > GetScrollX() + w)
            continue;
        auto &[key, gain] = levels()[i];
        auto &c = channels[key];
        PushID(i);
        ImU32 color = rackView ? colors[i % std::size(colors)] : gold;
        if (rackView || i == busIndex)
            d->AddRectFilled({x, a.y}, {x + stride, a.y + height},
                             tint(color, i == busIndex ? (rackView ? 22.f : 16.f) / 255 : 8.f / 255));
        if (rackView && i == busIndex)
            d->AddRectFilled({x, a.y}, {x + stride, a.y + 2}, color);
        d->AddLine({x + stride - 1, a.y}, {x + stride - 1, a.y + height}, grid);
        ui::push_font_small();
        if (mixButton({x, a.y + 1}, stride - 1, (rackView ? routeTop : barTop) - 1, "name", mixTitle(key)))
            busIndex = i;
        if (IsItemHovered())
        {
            SetTooltip("%s   Double-click for DSP, right-click for send and pan", mixTitle(key).c_str());
            if (IsMouseDoubleClicked(0))
            {
                busIndex = i;
                mixOpen();
            }
            if (IsMouseClicked(1))
                OpenPopup("trim");
        }
        if (rackView)
        {
            String route = key.empty() ? "Output" : mixTitle(c.target);
            if (auto it = mixCaptureRoutes.find(key); it != mixCaptureRoutes.end())
                route = it->second;
            float rw = std::min(stride - 10, CalcTextSize(route.c_str()).x + 27);
            if (mixButton({center - rw / 2, a.y + routeTop}, rw, routeH, "route", "", IM_COL32(11, 11, 12, 255)))
                OpenPopup("trim");
            labelAt({center - rw / 2 + 6, a.y + routeTop}, rw - 21, routeH, route, ink);
            ui::draw_icon(d, Icon::ChevronDown, {center + rw / 2 - 10, a.y + routeTop + routeH / 2}, 10, ink);
            auto &fx = c.current().fx;
            std::vector<int> slots;
            for (int j = 0; j < int(fx.size()); ++j)
                if (!mixMakeup(fx, j))
                    slots.push_back(j);
            int n = std::min(3, int(slots.size()));
            int more = int(slots.size()) - n + int(c.paths.size()) - 1;
            int rows = std::max(1, n) + (more > 0);
            for (int j = 0; j <= rows; ++j)
            {
                PushID(j);
                bool add = j == rows;
                String caption = add      ? "drop effect"
                                 : j < n  ? mixEffect(fx[slots[j]].name)
                                 : j == 0 ? "No effects"
                                          : std::to_string(more) + " more";
                float inset = std::round(6 * sx);
                ImVec2 row{x + inset, a.y + std::round(insertsTop + j * slot)};
                if (mixButton(row, stride - 2 * inset - 1, std::round(slot - 3 * sy), "insert", caption,
                              add ? 0 : IM_COL32(27, 27, 31, 255), add || (j >= n && j > 0) ? faintLabel : muted, 0))
                {
                    busIndex = i;
                    if (j < n)
                        c.slot = slots[j];
                    else
                        mixOpen(add);
                }
                if (add)
                {
                    auto end = GetItemRectMax();
                    constexpr ImU32 dash = IM_COL32(44, 44, 49, 255);
                    mixDash(row, {end.x, row.y}, dash);
                    mixDash({row.x, end.y}, end, dash);
                    mixDash(row, {row.x, end.y}, dash);
                    mixDash({end.x, row.y}, end, dash);
                    if (BeginDragDropTarget())
                    {
                        if (auto payload = AcceptDragDropPayload("RVFX"))
                        {
                            busIndex = i;
                            addEffect(*static_cast<const int *>(payload->Data));
                        }
                        EndDragDropTarget();
                    }
                }
                PopID();
            }
        }

        ui::pop_font();
        float top = a.y + std::round(barTop), bottom = top + std::round(barHeight);
        float rail = std::round(center - 13 * sx);
        SetCursorScreenPos({rail - 14, top});
        InvisibleButton("gain", {28, barHeight});
        // Fader scale knots {dB, travel}: the console scale above -12 dB, compressed toward the
        // quiet end. The bottom and top knots are the bank's authoring gain range.
        static constexpr std::pair<float, float> faderScale[]{
            {gainFloorDb, 0.f}, {-36.f, .154f}, {-12.f, .4036f}, {0.f, .682f}, {gainCeilDb, .9604f}};
        auto along = [](float x, bool fromDb) {
            auto in = [&](const auto &k) {
                return fromDb ? k.first : k.second;
            };
            auto out = [&](const auto &k) {
                return fromDb ? k.second : k.first;
            };
            for (size_t k = 1; k < std::size(faderScale); ++k)
                if (x <= in(faderScale[k]) || k + 1 == std::size(faderScale))
                {
                    const auto &a = faderScale[k - 1], &b = faderScale[k];
                    return out(a) + (x - in(a)) * (out(b) - out(a)) / (in(b)-in(a));
                }
            return out(faderScale[0]);
        };
        auto fraction = [&](float db) {
            return along(db, true);
        };
        if (IsItemActive())
        {
            float u = std::clamp((bottom - GetIO().MousePos.y) / barHeight, 0.f, 1.f);
            gain = std::clamp(along(u, false), rsr::MilesBankProfile::gain_db_min,
                              key.empty() ? 0.f : rsr::MilesBankProfile::gain_db_max);
            busIndex = i;
            sendMix();
        }
        if (key.empty() && RSR_TUT_FLOAT("reaudition.mix.master_gain", &gain))
            sendMix();
        if (IsItemHovered())
            SetTooltip("%+.1f dB", gain);
        float y = std::round(bottom - fraction(gain) * barHeight);
        d->AddRectFilled({rail - 3 * sx, top}, {rail + 3 * sx, bottom}, trackColor, 3);
        d->AddRectFilled({rail - thumbW, y - thumbH}, {rail + thumbW, y + thumbH}, IM_COL32(58, 58, 64, 255), 3);
        d->AddRectFilled({rail - thumbW + 1, y - thumbH}, {rail + thumbW - 1, y - thumbH + 2}, color, 1);
        mixMeter({center, top}, bottom - top, key, meterW, rackView, true);
        if (rackView)
        {
            ui::push_font_small();
            float scaleX = center + 2 * meterW + 4;
            constexpr std::pair<int, float> ticks[] = {{6, 0}, {0, .28f}, {-12, .55f}, {-36, .80f}};
            for (auto [db, offset] : ticks)
                labelAt({scaleX, top + barHeight * offset}, std::max(24.f, 40 * sx + center - scaleX), 11,
                        db == 6 ? "+6" : std::to_string(db), faintLabel, 1);
            ui::pop_font();
        }
        else
            ui::push_font_small();
        float buttonsY = bottom + std::round(std::max(18.f, (rackView ? 31 : 25) * sy));
        float buttonH = std::round(std::max(16.f, 20 * sy));
        if (mixButton({x, bottom}, stride - 1, buttonsY - bottom, "gain options", number(gain, "%+.1f"), 0,
                      rackView ? ink : muted))
            OpenPopup("trim");
        if (key.empty())
            RSR_TUT_TARGET("reaudition.mix.gain_number");
        if (!rackView)
            ui::pop_font();
        if (mixButton({center - 27 * sx, buttonsY}, 26 * sx, buttonH, "mute", "M", c.mute ? red : chip,
                      c.mute ? dark : muted, .5f, 10))
        {
            c.mute = !c.mute;
            sendMix();
        }
        if (key.empty())
            RSR_TUT_TARGET("reaudition.mix.mute");
        if (mixButton({center + 2 * sx, buttonsY}, 22 * sx, buttonH, "solo", "S", c.solo ? gold : chip,
                      c.solo ? dark : muted, .5f, 10))
        {
            c.solo = !c.solo;
            sendMix();
        }
        if (key.empty())
            RSR_TUT_TARGET("reaudition.mix.solo");
        mixTrim(c, i);
        PopID();
    }
    EndChild();
}
// Only the offscreen fixture supplies these analysis channels.
std::vector<std::vector<float>> mixCaptureBins, mixCapturePeaks;
std::vector<float> mixCaptureHistory, mixCaptureSpectrum, mixCaptureEq;
static void mixEnvelope(ImVec2 center, float width, float height, const std::vector<float> &peaks, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    // Integrate the fractional pixels along the envelope boundary. A quiet tail
    // narrower than 1 pixel should fade gradually, without gaps or a hard floor.
    if (width <= 0 || peaks.size() < 2)
        return;
    auto coverage = [&](float amount) {
        ImU32 alpha = ImU32((color >> IM_COL32_A_SHIFT) * std::clamp(amount, 0.f, 1.f));
        return (color & ~IM_COL32_A_MASK) | (alpha << IM_COL32_A_SHIFT);
    };
    for (int j = 0; j < int(std::round(width)); ++j)
    {
        float sample = (j + .5f) * (peaks.size() - 1) / width;
        size_t k = std::min(size_t(sample), peaks.size() - 2);
        float radius = std::lerp(peaks[k], peaks[k + 1], sample - k) * height * .5f;
        float x = center.x + j, top = center.y - radius, bottom = center.y + radius;
        float y1 = std::floor(top), y2 = std::floor(bottom);
        if (y1 == y2)
        {
            d->AddRectFilled({x, y1}, {x + 1, y1 + 1}, coverage(bottom - top));
            continue;
        }
        d->AddRectFilled({x, y1}, {x + 1, y1 + 1}, coverage(y1 + 1 - top));
        if (y1 + 1 < y2)
            d->AddRectFilled({x, y1 + 1}, {x + 1, y2}, color);
        d->AddRectFilled({x, y2}, {x + 1, y2 + 1}, coverage(bottom - y2));
    }
}
void mixSpectrogram(const Clip &it, ImVec2 p, float w, float h)
{
    if (!mixCaptureBins.empty())
    {
        auto d = ImGui::GetWindowDrawList();
        float dy = h / mixCaptureBins.size(), dx = w / mixCaptureBins.front().size();
        for (size_t k = 0; k < mixCaptureBins.size(); ++k)
        {
            for (size_t i = 0; i < mixCaptureBins[k].size(); ++i)
            {
                float v = mixCaptureBins[k][i];
                int r = int(11 + 217 * v);
                int g = r < 72 ? int(4 + .61f * r) : r < 184 ? int(.79f * r - 10) : int(1.48f * r - 146);
                int b = r < 71 ? 11 : r < 184 ? int(.3f * r - 11) : int(1.36f * r - 208);
                d->AddRectFilled({p.x + i * dx, p.y + k * dy}, {p.x + (i + 1) * dx, p.y + (k + 1) * dy},
                                 IM_COL32(r, g, b, 255));
            }
        }
        return;
    }
    if (audio.length <= 0 || (native.decode ? it.asset != decodedId : it.file != projectFile))
        return;
    auto d = ImGui::GetWindowDrawList();
    int frames = int(audio.spectrum.size());
    int columns = std::clamp(int(w), 1, frames);
    int bins = int(audio.spectrum.front().size());
    for (int i = 0; i < columns; ++i)
    {
        float t = (i + .5f) / columns;
        float time = it.start + it.slip + (it.reverse ? 1 - t : t) * (it.end - it.start);
        if (time < 0 || time >= audio.length)
            continue;
        int frame = std::min(frames - 1, int(time / audio.length * frames));
        int radius = frames / columns / 2;
        float x = p.x + w * i / columns, x2 = p.x + w * (i + 1) / columns;
        for (int k = 0; k < bins; ++k)
        {
            float sum = 0;
            int first = std::max(frame - radius, 0), last = std::min(frame + radius, frames - 1);
            for (int j = first; j <= last; ++j)
                sum += audio.spectrum[j][k];
            float energy = std::clamp(sum / (last - first + 1) + it.gain / 80, 0.f, 1.f);
            int level = int(235 * energy * energy * energy);
            d->AddRectFilled({x, p.y + h * (bins - k - 1) / bins}, {x2 + .5f, p.y + h * (bins - k) / bins + .5f},
                             IM_COL32(13 + level, 11 + level * 7 / 10, 10 + level / 5, 255));
        }
    }
}
void mixDeck(float width, float height)
{
    using namespace ImGui;
    auto d = GetWindowDrawList();
    auto a = GetCursorScreenPos();
    float side = width > 800 ? std::max(254.f, width * .194f) : expanded && width > 325 ? 220.f : 0.f;
    if (side)
        side = ui::pane_edge("reaudition.mix.levels", ui::PaneSide::Right, a, {width, height}, side,
                             ui::pane_list_least(), width - ui::pane_form_least());
    float gutter = width - side > 540 ? std::clamp(width * .108f, 165.f, 200.f) : 0;
    float w = width - side - gutter;
    int count = 0;
    for (auto &it : clips)
        if (it.chosen && it.end > it.start)
            ++count;
    int voices = std::min(count, 6);
    float line = std::clamp(height * (46.f / 557), std::min(height * .1f, 30.f), 46.f);
    float spec = height - line * voices - height * (31.f / 557);
    ImVec2 p{a.x + gutter, a.y};
    auto pair = [&](float x, float y, float span, const char *label, const String &value, ImU32 col = ink) {
        labelAt({x, y}, span * .48f, 21, label, muted);
        ui::push_font_small();
        labelAt({x + span * .43f, y}, span * .57f, 21, value, col, 1);
        ui::pop_font();
    };
    if (!gutter)
    {
        labelAt(a, width - side, 23, audition() + "    " + number(duration, "%.2f s"), ink);
        p.y += 23;
        spec -= 23;
    }
    if (gutter)
    {
        labelAt({a.x + 12, a.y + 3}, gutter - 20, 25, audition(), ink);
        pair(a.x + 12, a.y + 23, gutter - 24, "Length", number(duration, "%.2f s"));
        pair(a.x + 12, a.y + 41, gutter - 24, "Voices", std::to_string(voices) + " of " + std::to_string(count));
        pair(a.x + 12, a.y + 59, gutter - 24, "Peak", peak > 0 ? number(20 * std::log10(peak), "%.1f dB") : "n/a");
        d->AddLine(p, {p.x, p.y + spec}, grid);
    }
    SetCursorScreenPos(p);
    if (InvisibleButton("seek", {w, height - (p.y - a.y)}) || IsItemActive())
    {
        cursor = duration * std::clamp((GetIO().MousePos.x - p.x) / w, 0.f, 1.f);
        if (device.handle && IsItemDeactivated())
            startPreview(cursor);
    }
    if (localPreview() && !audio.spectrum.empty())
    {
        Clip signal = previewClip();
        if (!native.decode && count > 1)
        {
            signal.start = signal.slip = signal.gain = 0;
            signal.end = duration;
            signal.reverse = false;
        }
        // Average in time to keep the energy and contrast of transients at every zoom.
        mixSpectrogram(signal, p, w, spec);
    }
    int row = 0;
    for (auto &it : clips)
    {
        if (row == voices || duration <= 0)
            break;
        if (!it.chosen || it.end <= it.start)
            continue;
        float top = p.y + spec + line * row++, mid = top + line * .5f + .5f;
        d->AddLine({a.x, top}, {p.x + w, top}, grid);
        if (gutter && line < 26)
        {
            labelAt({a.x + 12, top}, gutter - 18, line, it.name, ink);
        }
        else if (gutter)
        {
            labelAt({a.x + 12, top}, gutter - 18, line * .5f, it.name, ink);
            labelAt({a.x + 12, mid}, gutter - 18, line * .5f, mixTitle(flowRoute(&it)), mixFaint);
        }
        float length = (it.end - it.start) * it.stretch;
        if (row <= int(mixCapturePeaks.size()))
        {
            mixEnvelope({p.x + w * it.delay / duration, mid}, w * length / duration, line * 34 / 46,
                        mixCapturePeaks[row - 1], tint(gold, .75f));
            continue;
        }
        for (int j = 0; j < int(w); ++j)
        {
            float t = (duration * j / w - it.delay) / length;
            if (t < 0 || t > 1)
                continue;
            float radius = std::pow(amplitude(it, it.reverse ? 1 - t : t, w * length / duration), .78f) * line * .39f;
            if (radius > 0)
            {
                radius = std::max(.5f, radius);
                d->AddRectFilled({p.x + j, mid - radius}, {p.x + j + 1, mid + radius}, tint(gold, .82f));
            }
        }
    }
    float play = p.x + w * std::clamp(cursor / std::max(duration, .001f), 0.f, 1.f);
    d->AddRectFilled({play - 6, a.y}, {play + 6, a.y + height}, tint(lightGold, .078f));
    d->AddLine({play, a.y}, {play, a.y + height}, lightGold, 1.35f);
    if (side)
    {
        float x = p.x + w;
        d->AddLine({x, a.y}, {x, a.y + height}, grid);
        int n = std::min(4, int(buses.size()));
        float step = (side - 18) / n, mh = height * (300.f / 557);
        float meterTop = std::max(24.f, height * (36.f / 557));
        for (int i = 0; i < n; ++i)
        {
            auto &key = levels()[i].first;
            float labelStart = x + 9 + i * step;
            labelAt({labelStart, a.y + 3}, step, 21, mixTitle(key), muted, .5f);
            float meterWidth = std::clamp(std::round(side / 36), 7.f, 10.f);
            mixMeter({labelStart + step / 2 - meterWidth - 1, a.y + meterTop}, mh, key, meterWidth, true);
            float v = std::max(meterLevel(key, 0), meterLevel(key, 1));
            ui::push_font_small();
            float db = mixCaptureDb.contains(key) ? mixCaptureDb.at(key) : 20 * std::log10(std::max(.000016f, v));
            labelAt({labelStart, a.y + meterTop + mh}, step, 21,
                    v > 0 ? number(db, db <= -10 ? "%.0f" : "%.1f") : "n/a", ink, .5f);
            ui::pop_font();
        }
        float y = a.y + height * (369.f / 557);
        d->AddLine({x, y}, {x + side, y}, grid);
        auto &signal = processed.pcm.empty() ? audio : processed;
        auto &loud = signal.shortTerm;
        float stepY = std::clamp(height * (22.f / 557), 16.f, 22.f);
        if (!loud.empty())
        {
            auto frame = std::min(loud.size() - 1, size_t(std::max(cursor, 0.f) * 10));
            pair(x + 12, y + 5, side - 24, "Short term", number(loud[frame], "%.1f LUFS"));
            pair(x + 12, y + 5 + stepY, side - 24, "Integrated", number(signal.integrated, "%.1f LUFS"));
            pair(x + 12, y + 5 + 2 * stepY, side - 24, "True peak",
                 number(20 * std::log10(std::max(.000016f, signal.interpolatedPeak)), "%.1f dBTP"), gold);
            labelAt({x + 12, y + 5 + 3 * stepY}, side - 24, 20, "Loudness history", muted);
            float top = y + 9 + 4 * stepY, middle = (top + a.y + height) / 2;
            if (!mixCaptureHistory.empty())
                mixEnvelope({x + 13, a.y + height * (510.f / 557)}, side - 26, height * (70.f / 557), mixCaptureHistory,
                            tint(gold, .35f));
            else
            {
                for (int i = 0; i < int(side - 24); ++i)
                {
                    float v = loud[std::min(loud.size() - 1, size_t(i * loud.size() / (side - 24)))];
                    float r = std::clamp(1 + v / 36, 0.f, 1.f) * std::max(1.f, middle - top);
                    if (!signal.pcm.empty())
                    {
                        float energy = 0;
                        for (int j = 0; j < 20; ++j)
                        {
                            auto sample = signal.pcm[std::min(
                                signal.pcm.size() - 1, size_t((i + j * .05f) * signal.pcm.size() / (side - 24)))];
                            energy += sample * sample;
                        }
                        r *= std::min(1.27f, .32f + .68f * std::sqrt(energy));
                    }
                    d->AddLine({x + 12 + i, middle - r}, {x + 12 + i, middle + r}, tint(gold, .32f));
                }
            }
        }
        else
        {
            pair(x + 12, y + 5, side - 24, "Master peak", peak > 0 ? number(20 * std::log10(peak), "%.1f dB") : "n/a");
        }
        if (expanded)
        {
            SetCursorScreenPos({x + 1, a.y});
            PushStyleColor(ImGuiCol_ChildBg, mixPanel);
            BeginChild("level history", {side - 1, height});
            PopStyleColor();
            meters();
            EndChild();
        }
    }
    SetCursorScreenPos(a);
    Dummy({width, height});
}
// Plot the selected chain at the play position. The transfer plots use
// input level on the horizontal axis, the filter plots use log frequency.
void mixSpectrum(ImVec2 a, float w, float h, ImU32 color)
{
    if (audio.spectrum.empty() || audio.length <= 0)
        return;
    auto d = ImGui::GetWindowDrawList();
    if (!mixCaptureSpectrum.empty())
    {
        auto flags = d->Flags;
        d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        float dx = w / (mixCaptureSpectrum.size() - 1), base = a.y + h;
        for (size_t i = 1; i < mixCaptureSpectrum.size(); ++i)
        {
            float x = a.x + dx * i;
            d->AddQuadFilled({x - dx, base - h * mixCaptureSpectrum[i - 1]}, {x, base - h * mixCaptureSpectrum[i]},
                             {x, base}, {x - dx, base}, tint(color, h > 0 && lanes && w > 600 ? .15f : .08f));
        }
        d->Flags = flags;
        return;
    }
    int index = std::clamp(int(cursor / audio.length * audio.spectrum.size()), 0, int(audio.spectrum.size()) - 1);
    auto point = [&](int i) {
        float sum = 0;
        for (int j = -2; j <= 2; ++j)
            sum += audio.spectrum[std::clamp(index + j, 0, int(audio.spectrum.size()) - 1)][i];
        return ImVec2{a.x + w * i / 31, a.y + h * (1 - sum * .16f)};
    };
    auto prev = point(0);
    for (int i = 1; i < 32; ++i)
    {
        auto q = point(i);
        d->AddQuadFilled(prev, q, {q.x, a.y + h}, {prev.x, a.y + h}, tint(color, .13f));
        prev = q;
    }
}
static void mixDash(ImVec2 a, ImVec2 b, ImU32 col, float thickness = 1)
{
    auto d = ImGui::GetWindowDrawList();
    float len = std::hypot(b.x - a.x, b.y - a.y);
    auto point = [&](float t) {
        return ImVec2{std::lerp(a.x, b.x, t / len), std::lerp(a.y, b.y, t / len)};
    };
    for (float i = 0; i < len; i += 7)
        d->AddLine(point(i), point(std::min(len, i + 4)), col, thickness);
}
static constexpr ImU32 mixGreen = IM_COL32(143, 207, 134, 255), mixRed = IM_COL32(226, 102, 92, 255),
                       mixYellow = IM_COL32(232, 185, 49, 255), mixPlot = IM_COL32(11, 11, 12, 255);
static ImU32 mixColor(const String &name)
{
    if (name == "Gate" || name == "Lowpass")
        return mixGreen;
    if (name == "Waveshaper")
        return mixRed;
    if (name == "Highpass")
        return mixYellow;
    if (name == "Chorus")
        return IM_COL32(111, 180, 220, 255);
    if (name == "Compress")
        return mixOrange;
    return effectColor(name);
}
// A smooth 2-pole rolloff. The wide overview uses one common log-frequency axis.
static float mixRolloff(float octave, float slope)
{
    return slope * std::log2(1 + std::exp2(4 * octave)) / 4;
}
void mixTrace(Effect &fx, ImVec2 a, float w, float h, bool groupedPlot = false)
{
    auto d = ImGui::GetWindowDrawList();
    auto &name = fx.name;
    auto color = mixColor(name);
    auto xy = [&](float u, float v) {
        return ImVec2{a.x + u * w, a.y + h * (1 - std::clamp(v, 0.f, 1.f))};
    };
    {
        d->AddRectFilled(a, xy(1, 0), mixPlot, 4);
        if (name == "EQ" || name == "Highpass" || name == "Lowpass")
            mixSpectrum(a, w, h, color);
        if (name == "Gate" || name == "Compress" || name == "Waveshaper")
            mixDash(xy(0, 0), xy(1, 1), grid);
    }
    auto &params = fx.params;
    if (fx.bypass)
        color = mixFaint;
    d->PushClipRect(a, xy(1, 0), true);
    if (name == "Gate")
    {
        float knee = std::clamp(1 + params[0].value / (mixCaptureBins.empty() ? 96.f : 109.f), 0.f, 1.f);
        d->PathLineTo(xy(0, 0));
        d->PathLineTo(xy(knee, knee + params[2].value / 96));
        d->PathLineTo(xy(knee, knee + params[3].value / 96));
        d->PathLineTo(xy(1, 1 + params[3].value / 96));
    }
    else if (name == "Compress")
    {
        float knee = std::clamp(1 + params[0].value / (mixCaptureBins.empty() ? 48.f : 45.f), 0.f, 1.f);
        d->PathLineTo(xy(0, 0));
        d->PathLineTo(xy(knee, knee));
        float slope = mixCaptureBins.empty() ? 1.f : 1.5f;
        d->PathLineTo(xy(1, knee + (1 - knee) * slope / std::max(slope, params[1].value)));
    }
    else if (name == "Waveshaper" && !mixCaptureBins.empty())
    {
        float mid = params[0].value, gain = std::pow(10.f, (params[2].value - params[3].value) / 20);
        d->PathLineTo(xy(0, 0));
        d->PathLineTo(xy(.7f * mid, .275f * gain));
        d->PathLineTo(xy(.4f + .6f * mid, .3f + .25f * gain));
        d->PathLineTo(xy(1, .77f + .11f * params[1].value));
    }
    else
    {
        for (int j = 0; j <= 259; ++j)
        {
            float u = j / 259.f, v = .5f;
            if (name == "Lowpass" || name == "Highpass")
            {
                bool low = name == "Lowpass";
                float center = std::log2(params[0].value / 20.f) / std::log2(1200.f);
                // Shift the detail axis with the cutoff so both sides of the knee stay visible.
                float position = mixCaptureBins.empty() ? center : (low ? .60f : .23f);
                float octave = (low ? u - position : position - u) * 9.5f;
                v -= mixRolloff(octave, (groupedPlot ? 1.96f : 1.74f) / 9.5f);
                v = std::max(2 / h, v);
            }
            else if (name == "Waveshaper")
            {
                v = std::min(params[1].value, u * std::pow(10.f, (params[2].value - params[3].value) / 20));
            }
            else if (name == "Chorus")
            {
                v += .7f * params[2].value * std::sin(u * 6.2831853f * params[1].value * .113f);
            }
            else if (name == "EQ" && !mixCaptureEq.empty())
            {
                float sample = u * (mixCaptureEq.size() - 1);
                int k = std::min(int(sample), int(mixCaptureEq.size()) - 2);
                v += (std::lerp(mixCaptureEq[k], mixCaptureEq[k + 1], sample - k) - .5f) * (lanes ? .73f : 1.f);
            }
            else
                v += response(fx, u, true) / 48;
            d->PathLineTo(xy(u, v));
        }
    }
    d->PathStroke(color, 0, std::clamp(w / 91, 1.4f, 2.f));
    d->PopClipRect();
}
// Draw the 270 degree scale with round caps, an inset hub and a radial index.
static void mixKnob(ImVec2 center, float diameter, float t, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    float scale = diameter / 34.f, radius = (diameter - 8 * scale) / 2;
    constexpr float start = 2.35619449f, sweep = 4.71238898f;
    float end = start + std::clamp(t, 0.f, 1.f) * sweep;
    auto radial = [&](float angle, float r) {
        return ImVec2{center.x + std::cos(angle) * r, center.y + std::sin(angle) * r};
    };
    auto arc = [&](float angle, ImU32 col) {
        if (angle > start)
        {
            d->PathArcTo(center, radius, start, angle, 36);
            d->PathStroke(col, 0, 4 * scale);
        }
        d->AddCircleFilled(radial(start, radius), 2 * scale, col);
        d->AddCircleFilled(radial(angle, radius), 2 * scale, col);
    };
    arc(start + sweep, IM_COL32(38, 38, 43, 255));
    arc(end, color);
    d->AddCircleFilled(center, 7 * scale, IM_COL32(27, 27, 31, 255));
    d->AddLine(center, radial(end, 6 * scale), ink, 2 * scale);
}
bool mixDial(const char *id, float &value, float low, float high, float w, ImU32 color, const String &caption,
             const String &units, bool compactDial = false, bool logarithmic = false, float diameter = 0,
             float arcFraction = -1)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    PushID(id);
    if (diameter <= 0)
        diameter = compactDial ? 22.f : 29.f;
    float labelH = compactDial ? 14.f : 16.f;
    InvisibleButton("dial", {w, diameter + 2 * labelH});
    bool active = IsItemActive();
    if (IsItemHovered())
    {
        SetTooltip("%s   %.2f", id, value);
        if (IsMouseDoubleClicked(0))
            OpenPopup("value");
    }
    float t = logarithmic ? std::log(std::max(low, value) / low) / std::log(high / low) : (value - low) / (high - low);
    if (active && IsMouseDragging(0, 0))
    {
        t = std::clamp(t - GetIO().MouseDelta.y * (GetIO().KeyShift ? .001f : .006f), 0.f, 1.f);
        value = logarithmic ? low * std::pow(high / low, t) : std::lerp(low, high, t);
    }
    valuePopup(id, value, low, high);
    if (arcFraction >= 0)
        t = arcFraction;
    else if (!mixCaptureBins.empty())
    {
        // The reference audition uses illustrative knob positions independent of DSP limits.
        if (caption == "Thresh")
            t = value <= -48 ? (value + 96) / 108 : .4444f + (value + 48) / 192;
        else if (caption == "Ratio")
            t = std::log(value) / std::log(52.f);
        else if (caption == "Cutoff")
            t = std::clamp(.35f + .35f * std::log2(value / 250) / 4, 0.f, 1.f);
        else if (caption == "Release")
            t = std::sqrt(value / 1000.f);
        else if (caption == "Make-up")
            t = value / 12;
        else if (caption == "Mid")
            t = (value + 24) / 30;
        else if (caption == "Wet path" || caption == "Main path")
            t = .7f + value / 40;
        else if (caption == "Route gain" || caption == "Bus gain")
            t = .75f + value / 16;
    }
    mixKnob({p.x + w / 2, p.y + diameter / 2}, diameter, t, color);
    String display = compact(value) + units;
    if (units == " Hz" && value >= 1000)
        display = compact(value / 1000) + " kHz";
    if (units == "k")
        display = compact(value / 1000) + "k";
    if (caption == "Make-up")
        display = number(value, "%+.0f");
    if (units == " dB" && std::abs(value) < 10 && value != std::round(value))
        display = number(value, "%.1f dB");
    if (caption == "Ratio" || caption == "Input min" || caption == "Input max")
        display = number(value, "%.1f");
    if (caption == "Smoothing" && mixCaptureLive >= 0 && value == .1f)
        display = "Miles";
    if (caption == "Depth" && !mixCaptureBins.empty())
        display = number(value * 400, "%.0f");
    if (caption == "Rail")
        display = number(20 * std::log10(std::max(.000016f, value)), "%.0f dB");
    ui::push_font_small();
    labelAt({p.x, p.y + diameter}, w, labelH, display, ink, .5f);
    labelAt({p.x, p.y + diameter + labelH}, w, labelH, caption, muted, .5f);
    ui::pop_font();
    PopID();
    return active;
}
// A compressor and its following gain block share one face in the serial rack.
// Both effects stay in the chain, including their separate bypass and edit states.
static bool mixMakeup(const std::vector<Effect> &fx, int i)
{
    return i > 0 && i < int(fx.size()) && fx[i - 1].name == "Compress" && fx[i].name == "GainBlock";
}
static int mixCardCount(const std::vector<Effect> &fx)
{
    int count = 0;
    for (int i = 0; i < int(fx.size()); ++i)
        if (!mixMakeup(fx, i))
            ++count;
    return count;
}
// Defer modifications until the card traversal has released all effect references.
std::array<int, 5> mixPendingDrop = {-1};
void mixFinishEdit()
{
    using namespace ImGui;
    auto &c = channel();
    auto [src, from, dst, to, copy] = mixPendingDrop;
    mixPendingDrop[0] = -1;
    if (src < 0)
    {
        if (!consoleOnly || GetIO().WantTextInput || commands || !IsWindowFocused(ImGuiFocusedFlags_ChildWindows) ||
            !IsKeyPressed(ImGuiKey_Delete, false) ||
            IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
            return;
        auto &chain = c.current().fx;
        if (c.slot >= 0 && c.slot < int(chain.size()))
        {
            int end = c.slot + 1;
            if (!lanes && mixMakeup(chain, end))
                ++end;
            chain.erase(chain.begin() + c.slot, chain.begin() + end);
            c.slot = std::clamp(c.slot, 0, std::max(0, int(chain.size()) - 1));
        }
        return;
    }
    if (src >= int(c.paths.size()) || dst < 0 || dst >= int(c.paths.size()))
        return;
    auto &sourceFx = c.paths[src].fx;
    auto &destFx = c.paths[dst].fx;
    if (from < 0 || from >= int(sourceFx.size()) || to < 0 || to > int(destFx.size()))
        return;
    int count = 1 + (!lanes && mixMakeup(sourceFx, from + 1));
    if ((src != dst || copy) && destFx.size() + count > 8)
    {
        notice = "Path full. Add a parallel path.";
        return;
    }
    std::vector<Effect> moved(sourceFx.begin() + from, sourceFx.begin() + from + count);
    if (!copy)
    {
        sourceFx.erase(sourceFx.begin() + from, sourceFx.begin() + from + count);
        if (src == dst && from < to)
            to = std::max(from, to - count + int(!lanes && mixMakeup(destFx, to - count + 1)) + 1);
    }
    to = std::min(to, int(destFx.size()));
    destFx.insert(destFx.begin() + to, moved.begin(), moved.end());
    c.lane = dst;
    c.slot = to;
}
void mixCard(int branchIndex, int index, float w, float h, bool grouped = false)
{
    using namespace ImGui;
    auto &c = channel();
    auto &fx = c.paths[branchIndex].fx[index];
    auto &name = fx.name;
    auto selectCard = [&]() {
        c.lane = branchIndex;
        c.slot = index;
    };
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    auto color = mixColor(name);
    bool selectedCard = !lanes && branchIndex == c.lane && index == c.slot;
    PushID(index);
    float scale = std::clamp(h / (grouped ? 180.f : lanes ? 168.f : 304.f), .62f, 1.f);
    float head = std::max(19.f, 30 * scale);
    d->AddRectFilled(a, {a.x + w, a.y + h}, IM_COL32(19, 19, 21, 255), 6);
    d->AddRectFilled(a, {a.x + w, a.y + head}, tint(color, .14f), 6, ImDrawFlags_RoundCornersTop);
    if (mixButton(a, 22, head, "enable", ""))
        fx.bypass = !fx.bypass;
    d->AddRectFilled({a.x + 6, a.y + head / 2 - 6}, {a.x + 18, a.y + head / 2 + 6}, fx.bypass ? grid : color, 2);
    if (!fx.bypass)
        ui::draw_icon(d, Icon::Check, {a.x + 12, a.y + head / 2}, 11, dark);
    if (mixButton({a.x + 22, a.y}, w - 22, head, "select", ""))
        selectCard();
    if (IsItemHovered() && IsMouseDoubleClicked(0))
    {
        selectCard();
        mixOpen();
    }
    SetItemTooltip("Double-click to edit the chain, right-click for all parameters");
    if (BeginPopupContextItem("card settings"))
    {
        selectCard();
        Dummy({270, 1});
        for (auto &param : fx.params)
            edit(param.name, param.value, param.lo, param.hi);
        auto &chain = c.paths[branchIndex].fx;
        if (!lanes && !grouped && mixMakeup(chain, index + 1))
        {
            auto &gain = chain[index + 1];
            auto &control = gain.params.front();
            Checkbox("Bypass make-up", &gain.bypass);
            edit(control.name, control.value, control.lo, control.hi);
        }
        if (pick("Edit chain"))
            mixOpen();
        EndPopup();
    }
    if (BeginDragDropTarget())
    {
        if (auto payload = AcceptDragDropPayload("RVMOVE"))
        {
            auto ids = static_cast<const int *>(payload->Data);
            mixPendingDrop = {ids[0], ids[1], branchIndex, index, int(GetIO().KeyAlt || GetIO().KeyCtrl)};
        }
        EndDragDropTarget();
    }
    if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        int ids[] = {branchIndex, index};
        SetDragDropPayload("RVMOVE", ids, sizeof ids);
        EndDragDropSource();
    }
    String title = mixEffect(name);
    String tag = name == "EQ"           ? std::to_string(fx.curve().bands.size()) + " effects"
                 : name == "Waveshaper" ? "GainBlock"
                                        : name;
    ui::push_font_small();
    float free = w - 36 - CalcTextSize(title.c_str()).x;
    labelAt({a.x + 24, a.y}, w - 28, head, title, fx.bypass ? muted : ink);
    if (free >= CalcTextSize(tag.c_str()).x)
        labelAt({a.x + w - free - 7, a.y}, free, head, tag, tint(color, .72f), 1);
    else if (grouped)
        SetItemTooltip("%s (%s)   Double-click to edit, right-click for parameters", title.c_str(), tag.c_str());
    ui::pop_font();
    float diameter = std::min(34.f, (lanes || grouped ? 36 : 39) * scale);
    float plotH = std::max(17.f, std::min((grouped ? 56.f
                                           : lanes ? 44.f
                                                   : 120.f) *
                                              scale,
                                          h - head - diameter - 28 - 14 * scale));
    float inset = std::round(10 * scale);
    ImVec2 plotPos{a.x + inset, a.y + head + 8 * scale};
    if (mixButton(plotPos, w - 2 * inset, plotH, "plot", ""))
        selectCard();
    mixTrace(fx, plotPos, w - 2 * inset, plotH, grouped);
    float y = plotPos.y + plotH + 6 * scale;
    if (name == "EQ")
    {
        int bands = int(fx.curve().bands.size());
        if (mixButton({a.x, y}, w, diameter + 28, "bands", ""))
            selectCard();
        mixKnob({a.x + w / 2, y + diameter / 2}, diameter, .3f + bands / 30.f, color);
        ui::push_font_small();
        labelAt({a.x, y + diameter}, w, 14, std::to_string(bands), ink, .5f);
        labelAt({a.x, y + diameter + 14}, w, 14, "Bands", muted, .5f);
        ui::pop_font();
    }
    else
    {
        auto &chain = c.paths[branchIndex].fx;
        bool makeup = !lanes && !grouped && mixMakeup(chain, index + 1);
        int count = std::min(int(fx.params.size()), grouped ? 1 : makeup ? 3 : 2);
        for (int j = 0; j < count; ++j)
        {
            int k = j;
            if (name == "Gate" && j == 1 && fx.params.size() > 6)
                k = 6;
            if (name == "Chorus" && fx.params.size() > 2)
                k = j + 1;
            if (name == "Waveshaper" && j == 0 && fx.params.size() > 2)
                k = 2;
            auto &param = makeup && j == 2 ? chain[index + 1].params.front() : fx.params[k];
            String full = param.name;
            String caption = full.substr(0, full.find(' '));
            if (caption == "Threshold")
                caption = "Thresh";
            String units = full.ends_with(" Hz")   ? (grouped && param.value >= 1000 ? "k" : " Hz")
                           : full.ends_with(" dB") ? " dB"
                           : full.ends_with(" ms") ? " ms"
                                                   : "";
            if ((lanes && name == "Compress") || caption == "Make-up")
                units.clear();
            SetCursorScreenPos({a.x + j * w / count, y});
            if (mixDial(param.name, param.value, param.lo, param.hi, w / count, color, caption, units, true,
                        param.lo == 20, diameter))
                selectCard();
        }
    }
    if (selectedCard)
        d->AddRect({a.x - 1, a.y - 1}, {a.x + w + 1, a.y + h + 1}, tint(gold, .2f), 7, 0, 2);
    d->AddRect(a, {a.x + w, a.y + h}, selectedCard ? gold : IM_COL32(38, 38, 43, 255), 6, 0, 1.f);
    SetCursorScreenPos(a);
    Dummy({w, h});
    PopID();
}
void mixList(float w, float h)
{
    using namespace ImGui;
    auto &c = channel();
    auto &fx = c.current().fx;
    auto d = GetWindowDrawList();
    float step = std::clamp(h * (44.f / 400), 22.f, 44.f);
    auto a = GetCursorScreenPos();
    if (mixButton(a, w, step, "dsp", mixTitle(buses[busIndex].first) + " DSP", 0, muted, 0))
        mixTree = !mixTree;
    if (BeginPopupContextItem("rack layout"))
    {
        MenuItem("Cards", nullptr, &mixCards);
        MenuItem("Lanes", nullptr, &lanes);
        if (MenuItem("Edit chain"))
            mixOpen();
        if (MenuItem("Add effect"))
            mixOpen(true);
        EndPopup();
    }
    a.y += step * .94f;
    bool send = !c.target.empty();
    int total = int(fx.size()) + int(send);
    for (int i = 0; i < total; ++i)
    {
        PushID(i);
        bool route = i == int(fx.size());
        String title = "Send", description;
        if (route)
            description = c.target + " " + compact(c.send) + " dB";
        else
        {
            auto &e = fx[i];
            title = e.name == "Lowpass" ? "Low pass" : mixEffect(e.name);
            if (e.bypass)
                description = "Bypassed";
            else if (e.name == "GainBlock" && !mixCaptureTransfer.empty())
                description = mixCaptureTransferName;
            else if (e.name == "EQ")
                description = std::to_string(e.curve().bands.size()) + " bands";
            else if (e.name == "Compress")
                description = compact(e.params[1].value) + " to 1";
            else if (!e.params.empty())
            {
                auto &param = e.params.front();
                description = number(param.value, "%.0f") + (param.lo == 20 ? " Hz" : String(" ") + param.name);
            }
        }
        if (mixButton(a, w, step - 5, "row", "", mixRaised, ink, 0))
        {
            if (route)
                OpenPopup("send route");
            else
                c.slot = i;
        }
        if (!route && IsItemHovered() && IsMouseDoubleClicked(0))
        {
            c.slot = i;
            mixOpen();
        }
        labelAt({a.x + 10, a.y}, w * .42f - 12, step - 5, title, ink);
        labelAt({a.x + w * .42f, a.y}, w * .58f - 10, step - 5, description, mixFaint, 1);
        if (BeginPopup("send route"))
        {
            InputText("Bus", &c.target);
            edit("Send", c.send, gainFloorDb, gainCeilDb, "%.1f dB");
            EndPopup();
        }
        PopID();
        a.y += step;
    }
    if (fx.empty())
    {
        if (mixButton(a, w, 28, "add", "Add effect"))
            mixOpen(true);
        return;
    }
    auto &fx0 = fx.front();
    labelAt(a, w, 24, fx0.name + " transfer", muted);
    a.y += 22;
    float plotW = w * (380.f / 620), plotH = h * .25f;
    if (mixButton(a, plotW, plotH, "transfer", ""))
        c.slot = 0;
    if (fx0.name != "GainBlock")
    {
        mixTrace(fx0, a, plotW, plotH);
        return;
    }
    d->AddRectFilled(a, {a.x + plotW, a.y + plotH}, IM_COL32(13, 13, 15, 255), 4);
    d->PushClipRect(a, {a.x + plotW, a.y + plotH}, true);
    for (int i = 1; i < 4; ++i)
    {
        float x = a.x + plotW * i / 4, y = a.y + plotH * i / 4;
        d->AddLine({x, a.y}, {x, a.y + plotH}, grid);
        d->AddLine({a.x, y}, {a.x + plotW, y}, grid);
    }
    float gain = fx0.bypass ? 0 : fx0.params[0].value;
    ImVec2 prev{};
    for (int i = 0; i < 5; ++i)
    {
        float t = mixCaptureTransfer.empty() ? i * .25f : mixCaptureTransfer[i].x;
        float value = mixCaptureTransfer.empty() ? std::clamp(t + gain / 96, 0.f, 1.f) : mixCaptureTransfer[i].y;
        ImVec2 q{a.x + t * plotW, a.y + plotH * (1 - value)};
        if (t > 0)
            d->AddLine(prev, q, gold, 1.8f);
        d->AddCircleFilled(q, 3, dark);
        d->AddCircle(q, 3, gold, 12, 1.5f);
        prev = q;
    }
    float x = a.x + plotW * std::clamp(mixCaptureTransfer.empty() ? peak : live, 0.f, 1.f);
    mixDash({x, a.y}, {x, a.y + plotH}, lightGold);
    d->PopClipRect();
}
void mixPaths(float w, float h)
{
    using namespace ImGui;
    auto &c = channel();
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    int count = int(c.paths.size());
    if (count > 1)
    {
        float graph = std::clamp(h * .15f, 29.f, 54.f);
        d->AddRectFilled(a, {a.x + w, a.y + graph}, mixPlot, 5);
        mixSpectrum(a, w, graph, gold);
        for (int k = 0; k < count; ++k)
        {
            auto &branch = c.paths[k];
            const bool auditionPlot = !mixCaptureSpectrum.empty();
            ImU32 color = k == 0 ? tint(gold, .44f) : k == 1 ? mixGreen : k == 2 ? mixYellow : hue(k);
            if (auditionPlot && k == 0)
                continue;
            for (int j = 0; j <= 259; ++j)
            {
                float u = j / 259.f;
                float loss = auditionPlot ? 0.f : -branch.gain / 96;
                for (auto &effect : branch.fx)
                {
                    if (effect.bypass)
                        continue;
                    bool low = effect.name == "Lowpass", high = effect.name == "Highpass";
                    if (auditionPlot && (low || high))
                    {
                        float octaves = std::log2(20 * std::pow(1000.f, u) / effect.params[0].value);
                        loss += mixRolloff(low ? octaves : -octaves, .146f);
                    }
                    else if (low || high || effect.name == "EQ" || effect.name == "Bandpass")
                        loss -= response(effect, u) / 96;
                }
                float y = std::clamp(graph * (.5f + loss), 1.5f, graph - 1.5f);
                d->PathLineTo({a.x + w * u, a.y + y});
            }
            d->PathStroke(color, 0, 1.6f);
        }
        a.y += graph + 6;
        h -= graph + 6;
    }
    int cols = std::clamp(int(w / 218), 1, std::min(count, 3));
    float col = (w * (1214.f / 1228) + 8) / cols - 8;
    for (int k = 0; k < count; ++k)
    {
        PushID(k);
        auto &branch = c.paths[k];
        ImVec2 pos{a.x + (col + 8) * (k % cols), a.y + (h + 6) * (k / cols)};
        SetCursorScreenPos(pos);
        PushStyleColor(ImGuiCol_ChildBg, IM_COL32(15, 15, 17, 255));
        BeginChild("path", {col, h}, 0, ImGuiWindowFlags_NoScrollbar);
        PopStyleColor();
        auto p = GetCursorScreenPos();
        auto span = GetContentRegionAvail().x;
        String id = "Path " + std::to_string(k + 1);
        if (mixButton(p, span - 25, 24, "select", ""))
        {
            c.lane = k;
            c.slot = 0;
        }
        labelAt({p.x + 6, p.y}, 52, 24, id, ink);
        labelAt({p.x + 60, p.y}, span - 88, 24, branch.name, muted);
        if (mixButton({p.x + span - 24, p.y}, 24, 24, "add", "+", 0, muted))
        {
            c.lane = k;
            c.slot = 0;
            mixOpen(true);
        }
        float cardH = std::clamp(h * (168.f / 296), 104.f, 168.f);
        for (int j = 0; j < int(branch.fx.size()); ++j)
        {
            SetCursorScreenPos({p.x + 6, p.y + 25 + j * (cardH + 6)});
            mixCard(k, j, span - 12, cardH);
        }
        SetCursorScreenPos({p.x + 6, p.y + 25 + branch.fx.size() * (cardH + 6)});
        edit("Path gain", branch.gain, gainFloorDb, gainCeilDb, "%.1f dB");
        EndChild();
        d->AddRect(pos, {pos.x + col, pos.y + h}, grid, 6);
        PopID();
    }
}
void mixDrop(const String &id)
{
    using namespace ImGui;
    if (BeginDragDropTarget())
    {
        if (auto p = AcceptDragDropPayload("RVCTRL"))
        {
            parameter = static_cast<const char *>(p->Data);
            target = id;
        }
        EndDragDropTarget();
    }
}
void mixChain(float w, float h)
{
    using namespace ImGui;
    auto &c = channel();
    int branchIndex = c.lane;
    auto &fx = c.current().fx;
    auto a = GetCursorScreenPos();
    auto d = GetWindowDrawList();
    int groups = int(c.paths.size()) - 1, n = int(fx.size());
    float outputH = consoleOnly ? std::clamp(h * .239f, 67.f, 108.f) : 0;
    float rowH = std::max(182.f, h - outputH - 5);
    float gap = std::clamp(w * .0235f, 12.f, 26.f);
    float addWidth = std::clamp(w * .064f, 46.f, 70.f);
    float units = 1.53f * groups;
    for (int j = 0; j < n; ++j)
        if (!mixMakeup(fx, j))
            units += fx[j].name == "Compress" ? 1.125f : 1.f;
    float gaps = gap * (mixCardCount(fx) + groups);
    float unit = std::clamp((w - addWidth - 3 - gaps) / std::max(1.f, units), 146.f, 196.f);
    bool scroll = units * unit + gaps + addWidth > w;
    float cardH = std::floor(rowH) - 2 - (scroll ? GetStyle().ScrollbarSize : 0);
    BeginChild("inserts", {w, rowH}, 0, scroll ? ImGuiWindowFlags_HorizontalScrollbar : ImGuiWindowFlags_NoScrollbar);
    auto p = GetCursorScreenPos();
    auto advance = [&](float width) {
        p.x += width + gap;
        ui::draw_icon(GetWindowDrawList(), Icon::ChevronRight, {p.x - gap / 2, p.y + cardH / 2}, 12, mixFaint);
    };
    PushID(branchIndex);
    for (int j = 0; j < n; ++j)
    {
        if (mixMakeup(fx, j))
            continue;
        float width = unit * (fx[j].name == "Compress" ? 1.125f : 1.f);
        SetCursorScreenPos(p);
        mixCard(branchIndex, j, width, cardH);
        advance(width);
    }
    PopID();
    for (int k = 0; k < int(c.paths.size()); ++k)
    {
        if (branchIndex == k)
            continue;
        PushID(k);
        auto &branch = c.paths[k];
        float width = unit * 1.53f;
        auto draw = GetWindowDrawList();
        bool enabled = std::any_of(branch.fx.begin(), branch.fx.end(), [](auto &e) { return !e.bypass; });
        draw->AddRectFilled(p, {p.x + width, p.y + 24}, tint(red, .16f), 5);
        if (mixButton(p, 20, 24, "group enable", ""))
        {
            for (auto &e : branch.fx)
                e.bypass = enabled;
        }
        draw->AddRectFilled({p.x + 5, p.y + 6}, {p.x + 17, p.y + 18}, enabled ? red : grid, 2);
        if (enabled)
            ui::draw_icon(draw, Icon::Check, {p.x + 11, p.y + 12}, 11, dark);
        if (mixButton({p.x + 20, p.y}, width - 20, 24, "group", branch.name, 0, ink, 0))
        {
            c.lane = k;
            c.slot = 0;
        }
        ui::push_font_small();
        labelAt({p.x + width * .50f, p.y}, width * .5f - 18, 24, "parallel path " + std::to_string(k + 1), mixRed, 1);
        ui::pop_font();
        ui::draw_icon(draw, Icon::ChevronDown, {p.x + width - 10, p.y + 12}, 10, mixRed);
        auto edge = tint(red, .56f);
        mixDash({p.x + 3, p.y}, {p.x + width - 3, p.y}, edge);
        mixDash({p.x, p.y + 3}, {p.x, p.y + cardH - 3}, edge);
        mixDash({p.x + width, p.y + 3}, {p.x + width, p.y + cardH - 3}, edge);
        mixDash({p.x + 3, p.y + cardH}, {p.x + width - 3, p.y + cardH}, edge);
        float tile = std::max(100.f, std::floor((width - 18) / 2));
        float sub = std::max(100.f, cardH * .595f);
        SetCursorScreenPos({p.x + 5, p.y + 26});
        BeginChild("group effects", {width - 10, sub}, 0, ImGuiWindowFlags_HorizontalScrollbar);
        float inside = sub - 2 - (branch.fx.size() > 2 ? GetStyle().ScrollbarSize : 0);
        for (int j = 0; j < int(branch.fx.size()); ++j)
        {
            if (j)
                SameLine(0, 5);
            mixCard(k, j, tile, inside, true);
        }
        EndChild();
        float knobSize = std::clamp(cardH * .117f, 20.f, 34.f);
        float knobY = p.y + sub + 28;
        SetCursorScreenPos({p.x + 9, knobY});
        mixDial("Wet path", branch.gain, gainFloorDb, gainCeilDb, width * .36f, mixRed, "Wet path", " dB", true, false,
                knobSize);
        SameLine(0, 0);
        mixDial("Main path", c.paths[branchIndex].gain, gainFloorDb, gainCeilDb, width * .36f, muted, "Main path",
                " dB", true, false, knobSize);
        if (mixButton({p.x + width * .8f, knobY}, 21, 17, "solo", "S", c.solo ? gold : mixRaised, c.solo ? dark : muted,
                      .5f, 8))
        {
            c.solo = !c.solo;
            sendMix();
        }
        SetItemTooltip("Solo bus");
        advance(width);
        PopID();
    }
    if (mixButton(p, addWidth, cardH, "add", "Add", 0, muted))
        mixOpen(true);
    auto end = GetItemRectMax();
    mixDash(p, {end.x, p.y}, grid);
    mixDash({end.x, p.y}, end, grid);
    mixDash(p, {p.x, end.y}, grid);
    mixDash({p.x, end.y}, end, grid);
    ui::draw_icon(GetWindowDrawList(), Icon::Plus, {p.x + addWidth / 2, p.y + cardH * .5f - 22}, 14, muted);
    EndChild();
    if (!consoleOnly)
        return;
    float y = a.y + rowH + 5;
    d->AddLine({a.x, y}, {a.x + w, y}, grid);
    auto &[key, gain] = levels()[busIndex];
    ui::push_font_small();
    if (mixButton({a.x, y + 3}, 105, outputH - 6, "output", mixTitle(key) + " output", 0, muted, 0))
        OpenPopup("trim");
    SetItemTooltip("Edit pan, send and path gain");
    mixTrim(c, busIndex);
    ui::pop_font();
    float x = a.x + 105;
    auto mapped = [&](const String &id) {
        return mappings.contains(key + "/" + parameter + "/" + id);
    };
    auto control = [&](const char *id, float &v, float limit, float span, const String &caption, const char *map) {
        SetCursorScreenPos({x, y + 4});
        float diameter = std::clamp(outputH - 37, 24.f, 40.f);
        mixDial(id, v, gainFloorDb, limit, span, caption.starts_with("Send") ? mixYellow : gold, caption, " dB", true,
                false, diameter);
        if (mapped(map))
        {
            bool route = caption == "Route gain";
            d->PathArcTo({x + span / 2, y + 4 + diameter / 2}, diameter / 2 + 1, route ? 4.45f : 2.35f, 5.18f, 20);
            d->PathStroke(blue, 0, 2);
        }
        mixDrop(map);
        x += span;
    };
    control("Route gain", c.route, 12, 80, "Route gain", "Route gain");
    control("Send", c.send, 12, 158, "Send to " + mixTitle(c.target), "Send");
    float before = gain;
    control("Bus gain", gain, key.empty() ? 0.f : 12.f, 72, "Bus gain", "Gain");
    if (before != gain)
        sendMix();
    if (a.x + w - x > 160)
    {
        d->AddRectFilled({x + 8, y + 9}, {a.x + w, y + 61}, dark, 5);
        ui::draw_icon(d, Icon::Sliders, {x + 22, y + 26}, 12, mixFaint);
        SetCursorScreenPos({x + 36, y + 14});
        ui::push_font_small();
        PushTextWrapPos(GetCursorPosX() + a.x + w - x - 44);
        TextColored(ColorConvertU32ToFloat4(muted), "Drop a parameter on a control to link it");
        ui::pop_font();
        PopTextWrapPos();
    }
}
static bool mixSegmented(const char *id, int &selected, const char **labels, int count)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    float width = 2;
    for (int i = 0; i < count; ++i)
        width += CalcTextSize(labels[i]).x + 16;
    GetWindowDrawList()->AddRectFilled(p, {p.x + width, p.y + 24}, mixPlot, 5);
    bool changed = false;
    PushID(id);
    BeginGroup();
    float x = p.x + 1;
    for (int i = 0; i < count; ++i)
    {
        float span = CalcTextSize(labels[i]).x + 16;
        if (mixButton({x, p.y + 1}, span, 22, labels[i], labels[i], selected == i ? gold : 0,
                      selected == i ? mixPlot : muted))
        {
            selected = i;
            changed = true;
        }
        x += span;
    }
    EndGroup();
    PopID();
    return changed;
}
void mixRack(float w, float h)
{
    using namespace ImGui;
    auto &c = channel();
    auto p = GetCursorScreenPos();
    auto title = mixTitle(levels()[busIndex].first) + " DSP";
    p.x += 10;
    w -= 20;
    if (!consoleOnly && !lanes && !mixCards)
    {
        SetCursorScreenPos(p);
        mixList(w, h);
        return;
    }
    float label = std::min(w * .34f, CalcTextSize(title.c_str()).x + 14);
    if (consoleOnly)
    {
        ui::draw_icon(GetWindowDrawList(), Icon::Sliders, {p.x + 7, p.y + 14}, 13, gold);
        p.x += 17;
        w -= 17;
    }
    if (mixButton({p.x, p.y + 2}, label, 24, "chain", title, 0, consoleOnly ? ink : muted, 0))
        mixTree = !mixTree;
    const char *names[] = {"Rack", "Lanes"};
    int viewMode = lanes;
    SetCursorScreenPos({p.x + label, p.y + 2});
    if (mixSegmented("layout", viewMode, names, 2))
        lanes = viewMode != 0;
    float labelStart = GetItemRectMax().x + 8;
    ui::push_font_small();
    if (lanes)
    {
        String info = std::to_string(c.paths.size()) + " of 8 parallel paths";
        if (mixButton({labelStart, p.y + 2}, p.x + w - labelStart, 25, "open", info, 0, mixFaint, 1))
            mixOpen();
    }
    else
    {
        float end = p.x + w - 30;
        auto chip = [&](String text, ImU32 color) {
            float span = CalcTextSize(text.c_str()).x + 14;
            if (end - span <= labelStart)
                return;
            GetWindowDrawList()->AddRectFilled({end - span, p.y + 4}, {end, p.y + 25}, mixRaised, 9);
            labelAt({end - span, p.y + 2}, span, 25, text, color, .5f);
            end -= span + 5;
        };
        chip(std::to_string(c.paths.size()) + " of 8 paths", muted);
        auto &chain = c.current().fx;
        int stages = int(chain.size());
        if (!mixCaptureEq.empty())
        {
            // The illustrated preset counts each band as a stage and folds make-up into the compressor.
            stages = mixCardCount(chain);
            for (auto &effect : chain)
                if (effect.name == "EQ")
                    stages += int(effect.curve().bands.size()) - 1;
        }
        chip("Path " + std::to_string(c.lane + 1) + "  " + std::to_string(stages) + " of 8 effects", gold);
        SetCursorScreenPos({p.x + w - 26, p.y + 1});
        if (ui::icon_button("open", Icon::Folder, "Edit chain"))
            mixOpen();
    }
    ui::pop_font();
    if (consoleOnly)
    {
        p.x -= 17;
        w += 17;
    }
    float header = std::clamp(h * (lanes ? .103f : .092f), 27.f, 44.f);
    SetCursorScreenPos({p.x, p.y + header});
    if (lanes)
        mixPaths(w, h - header);
    else
        mixChain(w, h - header);
}
bool mixMatrix = false;
// Unspecified breakpoints have the same uniform spacing as the DSP editor.
std::map<String, std::vector<float>> mixBreakpoints;
const std::vector<float> &mixPoints(const String &id) const
{
    static const std::vector<float> uniform{0, .25f, .5f, .75f, 1};
    auto it = mixBreakpoints.find(id);
    return it == mixBreakpoints.end() ? uniform : it->second;
}
static constexpr ImU32 mixCurveBlue = IM_COL32(111, 180, 220, 255), mixCurveFaint = IM_COL32(95, 91, 83, 255);
static void mixParameterIcon(ImVec2 center, const String &name, ImU32 color)
{
    auto d = ImGui::GetWindowDrawList();
    float x = center.x, y = center.y;
    if (name == "Distance")
    {
        d->AddCircle(center, 4.8f, color, 18, 1.2f);
        d->AddCircle(center, 1.6f, color, 12, 1.2f);
    }
    else if (name == "CodeValue")
        ui::draw_icon(d, Icon::Sliders, center, 13, color);
    else if (name == "Speed")
        d->AddTriangle({x - 3, y - 5}, {x + 5, y}, {x - 3, y + 5}, color, 1.2f);
    else if (name == "health_percent")
    {
        d->AddCircle({x - 2, y + 2}, 2.5f, color, 14, 1.2f);
        d->AddLine(center, {x + 5, y - 5}, color, 1.2f);
        d->AddLine({x + 3, y - 3}, {x + 5, y - 1}, color, 1.2f);
    }
    else
    {
        d->AddLine({x - 5, y - 5}, {x - 5, y + 5}, tint(color, .5f));
        d->AddLine({x - 5, y + 5}, {x + 5, y + 5}, tint(color, .5f));
        d->AddBezierCubic({x - 5, y + 5}, {x - 2, y + 5}, {x - 2, y - 4}, {x + 5, y - 5}, color, 1.2f);
    }
}
void mixParameters(float width)
{
    using namespace ImGui;
    auto p = GetCursorScreenPos();
    if (width > 935)
    {
        SetCursorScreenPos({p.x + 8, p.y + 1});
        PushStyleVar(ImGuiStyleVar_FramePadding, {2, 0});
        PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
        PushStyleVar(ImGuiStyleVar_ItemSpacing, {12, 3});
        PushStyleColor(ImGuiCol_FrameBg, mixPanel);
        presetsBar();
        PopStyleColor();
        PopStyleVar(3);
        if (!presetTools)
        {
            size_t total = 0;
            for (auto &branch : channel().paths)
                total += mixCardCount(branch.fx);
            ui::push_font_small();
            labelAt({p.x + 22 + ui::met().icon_button, p.y + 16}, 206, 17,
                    "Chain preset, " + std::to_string(total) + " effects" +
                        (presets.contains(presetName) ? ", user" : ""),
                    mixCurveFaint);
            ui::pop_font();
        }
        if (presetTools)
        {
            float bottom = GetCursorScreenPos().y;
            mixOptions({p.x + width - 30, p.y + 4});
            SetCursorScreenPos({p.x, bottom});
            return;
        }
    }
    float x = width > 935 ? GetItemRectMax().x + 12 : p.x;
    ui::push_font_small();
    float caption = CalcTextSize("Game parameters").x + 10;
    labelAt({x, p.y}, caption, 38, "Game parameters", muted);
    ui::pop_font();
    x += caption;
    String prefix = buses[busIndex].first + "/";
    std::set<String> names;
    for (auto &[key, mapping] : mappings)
        if (key.starts_with(prefix) && key.rfind('/') > prefix.size())
            names.insert(key.substr(prefix.size(), key.rfind('/') - prefix.size()));
    auto draw = GetWindowDrawList();
    auto parameterTab = [&](const String &id) {
        float w = CalcTextSize(id.c_str()).x + 54;
        if (x + w > p.x + width - 175)
            return;
        bool active = id == parameter;
        if (mixButton({x, p.y + 4}, w, 30, id.c_str(), "", active ? IM_COL32(24, 24, 27, 255) : 0))
        {
            parameter = id;
            // Selecting a parameter must not add the last parameter's target.
            String base = prefix + id + "/";
            auto it = mappings.lower_bound(base);
            if (!mappings.contains(base + target) && it != mappings.end() && it->first.starts_with(base))
                target = it->first.substr(base.size());
        }
        if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            SetDragDropPayload("RVCTRL", id.c_str(), id.size() + 1);
            EndDragDropSource();
        }
        if (active)
            draw->AddRectFilled({x + 2, p.y + 4}, {x + w - 2, p.y + 6}, gold, 1);
        draw->AddCircle({x + 18, p.y + 19}, 6, tint(mixCurveBlue, .9f), 20, 2);
        mixParameterIcon({x + 38, p.y + 19}, id, active ? ink : muted);
        labelAt({x + 51, p.y + 4}, w - 51, 30, id, active ? ink : muted);
        x += w + 3;
    };
    PushID("parameter tabs");
    if (!parameter.empty())
        parameterTab(parameter);
    names.erase(parameter);
    for (auto &id : mixParameterOrder)
        if (names.erase(id))
            parameterTab(id);
    for (auto &id : names)
        parameterTab(id);
    PopID();
    const char *modes[] = {"Curve", "Matrix"};
    int mappingMode = mixMatrix;
    SetCursorScreenPos({p.x + width - 150, p.y + 5});
    if (mixSegmented("mapping", mappingMode, modes, 2))
        mixMatrix = mappingMode;
    mixOptions({p.x + width - 180, p.y + 4});
    SetCursorScreenPos({p.x, p.y + 38});
}
void mixCurves(float width, float height)
{
    using namespace ImGui;
    if (mixMatrix)
    {
        if (BeginTable("mappings", 3, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg))
        {
            TableSetupColumn("Bus");
            TableSetupColumn("Game parameter");
            TableSetupColumn("Target");
            TableHeadersRow();
            for (auto &[key, line] : mappings)
            {
                auto first = key.find('/'), last = key.rfind('/');
                if (first == last)
                    continue;
                TableNextColumn();
                TextUnformatted(mixTitle(key.substr(0, first)).c_str());
                TableNextColumn();
                TextUnformatted(key.substr(first + 1, last - first - 1).c_str());
                TableNextColumn();
                TextUnformatted(key.substr(last + 1).c_str());
            }
            EndTable();
        }
        return;
    }
    auto d = GetWindowDrawList();
    auto a = GetCursorScreenPos();
    float side = ui::pane_edge("reaudition.mix.curve-targets", ui::PaneSide::Right, a, {width, height},
                               std::clamp(width * .198f, 282.f, 380.f), ui::pane_list_least(),
                               width - ui::pane_form_least());
    float span = width - side;
    float right = a.x + span;
    constexpr ImU32 plotBg = IM_COL32(11, 11, 12, 255), rule = IM_COL32(26, 26, 30, 255);
    d->AddRectFilled(a, {right, a.y + height}, plotBg);
    float header = std::clamp(height * .072f, 26.f, 34.f);
    d->AddRectFilled(a, {right, a.y + header}, mixPanel);
    d->AddLine(a, {a.x + width, a.y}, grid);
    d->AddLine({right, a.y}, {right, a.y + height}, grid);
    auto &key = levels()[busIndex].first;
    mixParameterIcon({a.x + 16, a.y + header / 2}, "", mixCurveBlue);
    String title = parameter.empty() ? "Game parameter" : parameter + " curves";
    float titleWidth = std::min(span - 245, CalcTextSize(title.c_str()).x + 14);
    if (mixButton({a.x + 26, a.y}, titleWidth, header, "name", title, 0, ink, 0))
        OpenPopup("targets");
    SetItemTooltip("Edit parameter and mapping targets");
    if (BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
    {
        SetDragDropPayload("RVCTRL", parameter.c_str(), parameter.size() + 1);
        EndDragDropSource();
    }
    if (BeginPopup("targets"))
    {
        SetNextItemWidth(200);
        InputTextWithHint("##rtpc", "Game parameter", &parameter);
        for (auto id : {"Gain", "Pitch", "Send", "Route gain", "Distance"})
        {
            if (pick(id, target == id, -1))
                target = id;
            mixDrop(id);
        }
        EndPopup();
    }
    if (parameter.empty())
        return;
    String prefix = key + "/" + parameter + "/";
    auto &current = mappings[prefix + target];
    const char *shapes[] = {"Linear", "Smooth", "Step"};
    SetCursorScreenPos({a.x + titleWidth + 26, a.y + (header - 24) / 2});
    mixSegmented("shape", current.shape, shapes, 3);
    if (span > 735)
    {
        ui::push_font_small();
        const char *hint = "Shift-drag drives the input while auditioning";
        float size = CalcTextSize(hint).x + 16;
        d->AddRectFilled({right - size - 6, a.y + header / 2 - 10}, {right - 6, a.y + header / 2 + 10}, mixRaised, 10);
        labelAt({right - size - 6, a.y}, size, header, hint, muted, .5f);
        ui::pop_font();
    }
    float x0 = a.x + 35, y0 = a.y + header + 8, w = span - 53, h = height - header - 29;
    auto point = [&](float x, float v) {
        return ImVec2{x0 + x * w, y0 + h * (1 - v)};
    };
    for (int i = 0; i <= 8; ++i)
        d->AddLine(point(i / 8.f, 0), point(i / 8.f, 1), rule);
    ui::push_font_small();
    for (int i = 0; i < 5; ++i)
    {
        float t = i / 4.f;
        d->AddLine(point(0, t), point(1, t), rule);
        labelAt({x0 + t * w - 24, y0 + h + 3}, 48, 18, number(std::lerp(current.low, current.high, t)), mixCurveFaint,
                .5f);
    }
    ui::pop_font();
    labelAt({a.x + 1, y0 - 10}, 29, 20, "0 dB", mixCurveBlue);
    labelAt({a.x + 2, y0 + h - 9}, 32, 20, "-96", mixCurveBlue);
    SetCursorScreenPos({x0 - 6, y0 - 6});
    InvisibleButton("curve", {w + 12, h + 12});
    auto interpolate = [&](const String &id, const Mapping &line, float u) {
        auto &xs = mixPoints(id);
        size_t i = 0;
        while (i + 2 < xs.size() && xs[i + 1] < u)
            ++i;
        float t = (u - xs[i]) / (xs[i + 1] - xs[i]);
        if (line.shape == 1)
        {
            // Horizontal cubic handles meet midway between adjacent breakpoints.
            float lo = 0, hi = 1;
            for (int j = 0; j < 10; ++j)
            {
                float m = (lo + hi) * .5f;
                if (m * (1.5f + m * (m - 1.5f)) < t)
                    lo = m;
                else
                    hi = m;
            }
            t = (lo + hi) * .5f;
            t = t * t * (3 - 2 * t);
        }
        if (line.shape == 2 && t < 1)
            t = 0;
        return std::lerp(line.points[i], line.points[i + 1], t);
    };
    if (IsItemActive())
    {
        float u = std::clamp((GetIO().MousePos.x - x0) / w, 0.f, 1.f);
        if (GetIO().KeyShift)
            live = u;
        else
        {
            auto &xs = mixPoints(prefix + target);
            auto it = std::min_element(xs.begin(), xs.end(),
                                       [&](float x, float z) { return std::abs(u - x) < std::abs(u - z); });
            current.points[it - xs.begin()] = std::clamp(1 - (GetIO().MousePos.y - y0) / h, 0.f, 1.f);
        }
    }
    auto curveColor = [](const String &id) {
        return id == "Route gain" ? gold
               : id == "Send"     ? mixCurveBlue
               : id == "Pitch"    ? hue(3)
               : id == "Distance" ? green
                                  : mixOrange;
    };
    int rows = 0;
    for (auto &[id, line] : mappings)
    {
        if (!id.starts_with(prefix))
            continue;
        ++rows;
        auto color = curveColor(id.substr(prefix.size()));
        int segments = std::max(80, int(w / 4));
        auto prev = point(0, line.points[0]);
        float phase = 0;
        auto flags = d->Flags;
        // The adjoining fill quads share edges. Antialias only the upper outline.
        d->Flags &= ~ImDrawListFlags_AntiAliasedFill;
        if (color != gold)
            d->PathLineTo(prev);
        for (int j = 1; j <= segments; ++j)
        {
            float t = float(j) / segments;
            auto q = point(t, interpolate(id, line, t));
            if (color == mixCurveBlue)
            {
                ImVec2 fill[] = {prev, q, {q.x, y0 + h}, {prev.x, y0 + h}};
                d->AddConvexPolyFilled(fill, 4, tint(color, .10f));
            }
            if (color == gold)
            {
                float len = std::hypot(q.x - prev.x, q.y - prev.y);
                for (float s = -phase; s < len; s += 10)
                {
                    if (s + 6 <= 0)
                        continue;
                    auto at = [&](float offset) {
                        float u = std::clamp(offset / len, 0.f, 1.f);
                        return ImVec2{std::lerp(prev.x, q.x, u), std::lerp(prev.y, q.y, u)};
                    };
                    d->AddLine(at(s), at(s + 6), color, 2);
                }
                phase = std::fmod(phase + len, 10.f);
            }
            else
                d->PathLineTo(q);
            prev = q;
        }
        d->Flags = flags;
        if (color != gold)
            d->PathStroke(color, 0, 2.6f);
        auto &xs = mixPoints(id);
        for (size_t j = 0; j < xs.size(); ++j)
        {
            auto q = point(xs[j], line.points[j]);
            if (color == mixCurveBlue)
            {
                d->AddRectFilled({q.x - 5, q.y - 5}, {q.x + 5, q.y + 5}, plotBg, 2);
                d->AddRect({q.x - 5, q.y - 5}, {q.x + 5, q.y + 5}, color, 2, 0, 2);
            }
            else
                d->AddCircleFilled(q, 4, color);
        }
    }
    float t = std::clamp(live, 0.f, 1.f);
    d->AddLine(point(t, 0), point(t, 1), lightGold);
    auto active = mappings.contains(prefix + "Send") ? prefix + "Send" : prefix + target;
    float value = mixCaptureLive >= 0 ? mixCaptureLive : interpolate(active, mappings.at(active), t);
    d->AddCircleFilled(point(t, value), 5, lightGold);
    ui::push_font_small();
    String reading = parameter + " " + number(live) + " live";
    float labelSize = std::min(CalcTextSize(reading.c_str()).x + 2, w - 20);
    float marker = x0 + t * w;
    float labelX = marker + 9 + labelSize < right ? marker + 9 : std::max(x0, marker - 9 - labelSize);
    labelAt({labelX, y0 - 1}, labelSize, 20, reading, lightGold);
    ui::pop_font();
    float inset = std::round(side * .044f);
    SetCursorScreenPos({right + inset, a.y + 8});
    BeginChild("curve targets", {side - 2 * inset, height - 12});
    PushStyleVar(ImGuiStyleVar_ItemSpacing, {5, 4});
    TextUnformatted(parameter.c_str());
    ui::push_font_small();
    TextDisabled("%d targets on %s", rows, mixTitle(key).c_str());
    auto row = [&](const String &id) {
        auto pos = GetCursorScreenPos();
        auto label = id == "Send"         ? "Send gain to " + mixTitle(channel().target)
                     : id == "Route gain" ? String("Main route gain")
                                          : id;
        float rw = GetContentRegionAvail().x;
        if (mixButton(pos, rw, 24, id.c_str(), "", mixRaised, ink, 0, 6))
            target = id;
        auto draw = GetWindowDrawList();
        draw->AddRectFilled({pos.x + 8, pos.y + 11}, {pos.x + 18, pos.y + 14}, curveColor(id));
        String tag = id == "Route gain" ? "route_gain_rtpc" : id == "Send" ? "gain_rtpc" : "";
        float tagRoom = rw - CalcTextSize(label.c_str()).x - 36;
        labelAt({pos.x + 24, pos.y}, rw - 30, 24, label, ink);
        ui::push_font_mono();
        bool mono = CalcTextSize(tag.c_str()).x <= tagRoom;
        if (!mono)
            ui::pop_font();
        if (CalcTextSize(tag.c_str()).x <= tagRoom)
            labelAt(pos, rw - 8, 24, tag, mixCurveFaint, 1);
        else
            SetItemTooltip("%s   %s", label.c_str(), tag.c_str());
        if (mono)
            ui::pop_font();
    };
    if (mappings.contains(prefix + "Send"))
        row("Send");
    for (auto &[id, line] : mappings)
        if (id.starts_with(prefix) && id != prefix + "Send")
            row(id.substr(prefix.size()));
    ui::pop_font();
    float dialWidth = std::min(69.f, (GetContentRegionAvail().x - 16) / 3);
    float diameter = std::clamp(height * .081f, 27.f, 38.f);
    mixDial("Input min", current.low, -100, 100, dialWidth, mixCurveBlue, "Input min", "", false, false, diameter,
            std::clamp(current.low, 0.f, 1.f));
    next();
    mixDial("Input max", current.high, 0, 100, dialWidth, mixCurveBlue, "Input max", "", false, false, diameter,
            std::clamp(current.high, 0.f, 1.f));
    next();
    mixDial("Smoothing", current.smoothing, 0, 1, std::max(dialWidth, CalcTextSize("Smoothing").x + 2), mixCurveFaint,
            "Smoothing", "", false, false, diameter, std::sqrt(std::max(0.f, current.smoothing)));
    ui::push_font_small();
    TextColored(ColorConvertU32ToFloat4(mixCurveFaint), "Shapes per segment, linear, smooth, step");
    ui::pop_font();
    PopStyleVar();
    EndChild();
}
void mixer()
{
    using namespace ImGui;
    auto a = GetCursorScreenPos();
    auto area = GetContentRegionAvail();
    float footer = std::clamp(std::floor(area.y * (23.f / 1014)), 17.f, 23.f);
    float width = area.x, height = std::max(566.f, std::floor(area.y) - (shelf ? 0 : footer));
    auto d = GetWindowDrawList();
    d->AddRectFilled(a, {a.x + width, a.y + height}, mixPanel);
    float top = 0;
    bool rackView = consoleOnly;
    if (!shelf)
    {
        float y = a.y + height, x = a.x + 8;
        d->AddRectFilled({a.x, y}, {a.x + width, y + footer}, IM_COL32(15, 15, 17, 255));
        d->AddLine({a.x, y}, {a.x + width, y}, grid);
        ui::push_font_small();
        auto hint = [&](const char *key, const char *caption) {
            float keyW = CalcTextSize(key).x + 9, span = CalcTextSize(caption).x + 15;
            if (!rackView && mixButton({x, y}, keyW + span, footer, key, ""))
            {
                if (String(key) == "M")
                {
                    channel().mute = !channel().mute;
                    sendMix();
                }
                else if (String(key) == "S")
                {
                    channel().solo = !channel().solo;
                    sendMix();
                }
                else if (String(key) == "Ctrl+Tab")
                    mix = false;
            }
            d->AddRectFilled({x, y + 2}, {x + keyW, y + footer - 1}, mixRaised, 3);
            labelAt({x, y}, keyW, footer, key, ink, .5f);
            labelAt({x + keyW + 4, y}, span, footer, caption, muted);
            x += keyW + span + 5;
        };
        if (rackView)
        {
            hint("Drag", "Assign or move");
            hint("Dbl-click", "Type value");
            hint("Alt+drag", "Copy effect");
            hint("Del", "Remove");
        }
        else
        {
            hint("M", "Mute");
            hint("S", "Solo");
            hint("Ctrl+Tab", "Studio or Mix");
        }
        if (a.x + width - x > 120)
            labelAt({x, y}, a.x + width - x - 8, footer,
                    rackView ? mixTitle(levels()[busIndex].first) + " selected"
                             : std::to_string(buses.size()) + " buses",
                    muted, 1);
        ui::pop_font();
    }
    SetCursorScreenPos(a);
    if (rackView)
    {
        mixParameters(width);
        top = presetTools ? std::max(37.f, GetCursorScreenPos().y - a.y) : 34.f;
    }
    else
    {
        const float least = height * .25f;
        float deck = ui::pane_edge("reaudition.mix.deck", ui::PaneSide::Top, a, {width, height},
                                   std::round(height * (557.f / 991)), least, height - least);
        mixDeck(width, deck);
        RSR_TUT_TARGET_RECT("reaudition.mix.deck", a, ImVec2(a.x + width, a.y + deck));
        auto p = ImVec2{a.x, a.y + deck};
        d->AddRectFilled(p, {a.x + width, p.y + 2}, gold);
        ui::draw_icon(d, Icon::Sliders, {p.x + 16, p.y + 13}, 14, gold);
        if (mixButton({p.x + 27, p.y + 1}, 150, 22, "console", "Mixer console", 0, ink, 0))
            shelf = !shelf;
        RSR_TUT_TARGET("reaudition.mix.console");
        if (mixButton({a.x + width - 72, p.y + 1}, 72, 23, "bus", "+  Bus", 0, muted))
        {
            left = 2;
            mixTree = !mixTree;
        }
        mixOptions({a.x + width - 95, p.y});
        top = deck + std::clamp(std::round(height * .034f), 23.f, 34.f);
    }
    SetCursorScreenPos({a.x, a.y + top});
    if (shelf)
    {
        consoleStrips(width, false, true);
        PushID("shelf rack");
        rack();
        PopID();
        return;
    }
    float content = width - (rackView ? 20 : 0);
    const ImVec2 upper{a.x, a.y + top};
    float mainH = height - top;
    if (rackView)
        mainH = ui::pane_edge("reaudition.rack.upper", ui::PaneSide::Top, upper, {content, height - top},
                              std::max(305.f, std::floor((height - top) * .494f)), (height - top) * .25f, height - top);
    float stripW = width < 820 ? content : std::floor(content * (rackView ? .389f : lanes ? .323f : .647f));
    if (stripW < content)
        stripW = ui::pane_edge(rackView ? "reaudition.rack.strips"
                               : lanes  ? "reaudition.lanes.strips"
                                        : "reaudition.mix.strips",
                               ui::PaneSide::Left, upper, {content, mainH}, stripW, ui::pane_list_least(),
                               content - ui::pane_form_least());
    if (rackView)
    {
        d->AddLine({a.x + content, a.y}, {a.x + content, a.y + height}, grid);
        mixMeter({a.x + content + 4, a.y + top + 6}, (height - top) * .95f, "", 5, true);
    }
    d->AddLine({a.x, a.y + top}, {a.x + content, a.y + top}, grid);
    mixStrips(stripW, mainH, rackView);
    if (stripW < content)
    {
        SetCursorScreenPos({a.x + stripW, a.y + top});
        BeginChild("mix rack", {content - stripW, mainH});
        mixRack(GetContentRegionAvail().x, GetContentRegionAvail().y);
        mixFinishEdit();
        EndChild();
    }
    if (rackView && height - top - mainH > 168 && content > 610)
    {
        SetCursorScreenPos({a.x, a.y + top + mainH});
        BeginChild("game parameter curves", {content, height - top - mainH});
        mixCurves(GetContentRegionAvail().x, GetContentRegionAvail().y);
        EndChild();
    }
}
