// The effects sheet uses a fixed design grid. Keep the plot scale independent of
// the dock size so that handles and time/frequency axes stay aligned as it scrolls.
static constexpr ImU32 sheetBlack = IM_COL32(11, 11, 12, 255), sheetLine = IM_COL32(38, 38, 43, 255),
                       sheetYellow = IM_COL32(232, 185, 49, 255), sheetFaint = IM_COL32(95, 91, 83, 255);
ImU32 sheetColor(int id) const
{
    if (id == fxCompress)
        return IM_COL32(240, 145, 60, 255);
    if (id == fxGate || id == fxWaveshaper)
        return IM_COL32(226, 102, 92, 255);
    if (id == fxReverb || id == fxConvolver)
        return IM_COL32(111, 180, 220, 255);
    if (id == fxDelay || id == fxChorus)
        return IM_COL32(143, 207, 134, 255);
    if (id == fxBandpass || id == fxFlanger)
        return IM_COL32(210, 139, 216, 255);
    if (id == fxLfeLowpass)
        return sheetYellow;
    return gold;
}

// The sheet can preview its example before the first source is available.
// Keep the two 200-bin envelopes in tenths of a plot unit, as authored.
bool sheetDemo() const
{
    return !captureLevels.empty() ||
           (projectFile.empty() && bank.empty() && audio.pcm.empty() && processed.pcm.empty() && !running);
}

static float sheetExampleLevel(bool impulse, int bin)
{
    static constexpr unsigned short spectrum[200] = {
        475,  529,  533,  581,  607,  573,  592,  705,  671,  696,  805,  779,  848,  841,  890,  872,  958,
        1018, 1018, 1079, 1111, 1087, 1202, 1227, 1242, 1259, 1381, 1341, 1368, 1386, 1370, 1392, 1338, 1381,
        1345, 1397, 1392, 1310, 1315, 1324, 1403, 1347, 1367, 1333, 1355, 1343, 1339, 1363, 1363, 1396, 1373,
        1398, 1390, 1404, 1370, 1316, 1389, 1399, 1392, 1356, 1370, 1316, 1380, 1352, 1321, 1296, 1378, 1391,
        1295, 1368, 1326, 1297, 1310, 1358, 1367, 1278, 1336, 1275, 1343, 1301, 1356, 1364, 1312, 1362, 1287,
        1260, 1312, 1250, 1265, 1284, 1302, 1252, 1237, 1321, 1259, 1324, 1314, 1257, 1262, 1265, 1274, 1266,
        1258, 1261, 1291, 1242, 1230, 1257, 1202, 1205, 1272, 1219, 1218, 1157, 1196, 1208, 1145, 1203, 1200,
        1136, 1191, 1169, 1186, 1147, 1179, 1178, 1097, 1096, 1156, 1181, 1100, 1117, 1125, 1091, 1090, 1079,
        1079, 1097, 1061, 1063, 1098, 1014, 1065, 1076, 1025, 1010, 1064, 999,  987,  1006, 1027, 958,  974,
        969,  1014, 966,  1003, 924,  934,  960,  977,  924,  893,  875,  910,  867,  924,  920,  843,  846,
        893,  868,  677,  613,  574,  576,  612,  540,  531,  521,  503,  484,  519,  420,  384,  463,  436,
        426,  347,  379,  354,  257,  288,  274,  231,  190,  140,  119,  79,   42};
    static constexpr unsigned short peaks[200] = {
        9,   18,  32,  50,  44,  51,  65,  99,  77,  121, 127, 99,  137, 139, 145, 208, 130, 129, 235, 184,
        168, 190, 202, 286, 195, 202, 261, 263, 332, 323, 253, 234, 346, 380, 215, 333, 353, 314, 239, 333,
        319, 230, 300, 230, 200, 245, 243, 251, 288, 314, 331, 331, 331, 298, 225, 204, 267, 254, 270, 186,
        199, 299, 252, 263, 179, 219, 286, 249, 292, 186, 218, 261, 214, 256, 225, 168, 164, 272, 164, 172,
        188, 232, 247, 200, 201, 233, 173, 182, 208, 209, 141, 148, 150, 213, 208, 236, 213, 157, 209, 231,
        163, 127, 163, 153, 141, 127, 134, 206, 124, 178, 138, 135, 194, 143, 131, 156, 177, 160, 189, 146,
        156, 172, 148, 170, 147, 117, 115, 170, 166, 181, 159, 149, 114, 169, 108, 132, 108, 126, 120, 128,
        149, 135, 111, 151, 147, 153, 93,  135, 154, 107, 102, 145, 112, 114, 142, 111, 98,  98,  106, 129,
        106, 132, 85,  96,  120, 110, 110, 137, 95,  88,  78,  105, 93,  103, 74,  73,  95,  117, 89,  125,
        104, 94,  114, 83,  103, 116, 98,  85,  72,  98,  76,  86,  94,  114, 100, 91,  108, 79,  82,  96};
    return impulse ? peaks[bin] / 850.f : spectrum[bin] / 2100.f;
}

// Browser fills are quantized as premultiplied sRGB. Resolve that rounding
// against the plot paper before handing straight-alpha colors to ImGui.
static ImU32 sheetFill(ImU32 color, float opacity, ImU32 paper = sheetBlack, bool opaque = false)
{
    const int a = int(std::round(opacity * 255));
    auto component = [&](int shift) {
        int src = (color >> shift) & 255, dst = (paper >> shift) & 255;
        int composite = (src * a + 127) / 255 + dst * (256 - a) / 256;
        return opaque ? composite : std::clamp(dst + ((composite - dst) * 255 + a / 2) / std::max(a, 1), 0, 255);
    };
    return IM_COL32(component(IM_COL32_R_SHIFT), component(IM_COL32_G_SHIFT), component(IM_COL32_B_SHIFT),
                    opaque ? 255 : a);
}

// Share the edges of adjoining samples. Only the outside of each envelope
// gets an antialias fringe, even for narrow peaks and near-silent intervals.
static void sheetEnvelope(ImDrawList *d, const ImVec2 *top, int count, float base, bool mirror, ImU32 fill)
{
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const ImU32 clear = fill & ~IM_COL32_A_MASK;
    d->PrimReserve((count - 1) * 18, count * 4);
    for (int j = 0; j < count; ++j)
    {
        const auto p = top[j];
        const float bottom = mirror ? 2 * base - p.y : base;
        const auto before = top[std::max(0, j - 1)], after = top[std::min(j + 1, count - 1)];
        float slope = (after.y - before.y) / (after.x - before.x);
        float aa = std::min(.5f * std::hypot(1.f, slope), (bottom - p.y) * .5f);
        const ImDrawIdx start = ImDrawIdx(d->_VtxCurrentIdx);
        d->PrimWriteVtx({p.x, p.y - aa}, uv, clear);
        d->PrimWriteVtx({p.x, p.y + aa}, uv, fill);
        const float tail = mirror ? aa : 0;
        d->PrimWriteVtx({p.x, bottom - tail}, uv, fill);
        d->PrimWriteVtx({p.x, bottom + tail}, uv, clear);
        if (j)
            for (int k = 0; k < 3; ++k)
            {
                const ImDrawIdx i = ImDrawIdx(start + k);
                d->PrimWriteIdx(i - 4);
                d->PrimWriteIdx(i);
                d->PrimWriteIdx(i + 1);
                d->PrimWriteIdx(i - 4);
                d->PrimWriteIdx(i + 1);
                d->PrimWriteIdx(i - 3);
            }
    }
}

void sheetPlot(int id, ImVec2 origin, Param *trim)
{
    using namespace ImGui;
    auto &fx = sheetEffects[id];
    auto &params = fx.params;
    const auto color = sheetColor(id);
    auto d = GetWindowDrawList();
    constexpr int plotWidth = 442;
    const float w = id == fxCompress ? 398.f : float(plotWidth), h = 210;
    auto at = [&](float x, float y) {
        return ImVec2(origin.x + x, origin.y + y);
    };
    SetCursorScreenPos(origin);
    InvisibleButton("graph", {w, h});
    const bool grab = IsItemActivated(), drag = IsItemActive() && IsMouseDragging(0);
    const auto key = GetID("point");
    const auto mouse = GetIO().MousePos;
    const float mx = std::clamp(mouse.x - origin.x, 0.f, w), my = std::clamp(mouse.y - origin.y, 0.f, h);
    auto assign = [](Param &p, float value) {
        p.value = std::clamp(value, p.lo, p.hi);
    };
    // Lock onto the closest control on press, even if the curves cross later.
    float nearest = FLT_MAX;
    auto point = [&](int index, float x, float y, ImU32 col = 0) {
        float distance = std::hypot(mx - x, my - y);
        if (grab && distance < nearest)
        {
            nearest = distance;
            GetStateStorage()->SetInt(key, index);
        }
        if (IsItemHovered() && distance < 10)
            SetMouseCursor(ImGuiMouseCursor_Hand);
        auto p = at(x, y);
        d->AddCircleFilled(p, 6, sheetBlack, 24);
        d->AddCircle(p, 6.5f, col ? col : color, 24, 2.4f);
        return drag && GetStateStorage()->GetInt(key) == index;
    };
    auto dash = [&](ImVec2 a, ImVec2 b, ImU32 col, float len = 4, float thickness = 1, float phase = 0) {
        float distance = std::hypot(b.x - a.x, b.y - a.y);
        auto along = [&](float u) {
            return ImVec2(std::lerp(a.x, b.x, u) - .5f, std::lerp(a.y, b.y, u) - .5f);
        };
        for (float j = -phase; j < distance && distance > 0; j += len + 3)
            if (j + len > 0)
                d->AddLine(along(std::max(0.f, j / distance)), along(std::min(1.f, (j + len) / distance)), col,
                           thickness);
        return std::fmod(distance + phase, len + 3);
    };
    auto note = [&](float x, float y, const String &s, ImU32 col = muted) {
        d->AddText(at(x, std::max(0.f, y - GetFontSize() * .82f)), col, s.c_str());
    };
    const auto &signal = post ? processed : audio;
    const bool demo = sheetDemo();
    auto tenth = [](float v) {
        return std::round(v * 10) * .1f;
    };
    // The SVG viewport clips traces and handles at the same radius as its fill.
    auto finishPlot = [&] {
        d->PopClipRect();
        constexpr float radius = 6;
        constexpr ImU32 paper = IM_COL32(19, 19, 21, 255);
        for (int corner = 0; corner < 4; ++corner)
        {
            float x = corner == 0 || corner == 3 ? w : 0;
            float y = corner < 2 ? h : 0;
            auto center = at(x == 0 ? radius : w - radius, y == 0 ? radius : h - radius);
            float theta = corner * IM_PI / 2;
            d->PathLineTo(at(x, y));
            d->PathArcTo(center, radius, theta + IM_PI / 2, theta, 6);
            d->PathFillConcave(paper);
        }
    };
    d->AddRectFilled(origin, at(w, h), sheetBlack, 6);
    d->PushClipRect(origin, at(w, h), true);
    if (id != 5 && id != 3 && id != 11)
    {
        constexpr ImU32 line = IM_COL32(26, 26, 30, 255);
        for (int j = 1; j < 6; ++j)
        {
            float x = std::round(w * j / 6), y = h * j / 6;
            d->AddLine(at(x - .5f, 0), at(x - .5f, h), line);
            d->AddLine(at(0, y - .5f), at(w, y - .5f), line);
        }
    }
    if (id == fxCompress)
    {
        // The compressor has a 60 dB input span. Include the optional output trim.
        float trigger = params[0].value, ratio = params[1].value;
        float spanDb = std::max(60.f, -trigger + 1);
        auto reduction = [&](float db) {
            return std::min(-params[5].value, std::max(0.f, db - trigger) * (1 - 1 / ratio));
        };
        auto outputY = [&](float db) {
            double u = (spanDb + db - reduction(db) + trim->value) / double(spanDb);
            return float(std::nearbyint(h * (1 - u)));
        };
        float tx = std::round(w * (1 + trigger / spanDb)), rx = std::round(w * (1 + trigger / (3 * spanDb)));
        dash(at(0, h), at(w, 0), sheetLine, 3);
        float floorY = std::round(h * (1 + params[5].value / 300));
        dash(at(0, floorY), at(w, floorY), IM_COL32(58, 58, 64, 255));
        d->AddLine(at(tx - .5f, 0), at(tx - .5f, h), tint(color, .35f));
        for (int j = 0; j <= 60; ++j)
            d->PathLineTo(at(std::round(w * j / 60), outputY(spanDb * (j - 60) / 60)));
        d->PathStroke(color, 0, 2.4f);
        if (point(0, tx, outputY(trigger)))
            assign(params[0], spanDb * (mx / w - 1));
        if (point(1, rx, outputY(trigger / 3)))
            assign(params[1], (-trigger * 2 / 3) / std::max(.001f, -my * spanDb / h - trim->value - trigger));
        float db = -96;
        if (!demo && !signal.pcm.empty() && signal.rate > 0)
        {
            auto end = std::min(signal.pcm.size(), size_t(std::max(cursor, 0.f) * signal.rate) + 1);
            size_t start = end - std::min(end, size_t(signal.rate / 50));
            double sum = 0;
            for (size_t j = start; j < end; ++j)
                sum += signal.pcm[j] * signal.pcm[j];
            db = 10 * float(std::log10(std::max(1e-10, sum / (end - start))));
        }
        if (demo)
            db = -12;
        d->AddCircleFilled(at(std::round(w * (1 + db / spanDb)), outputY(db)), 4, lightGold, 32);
        float attack = params[2].value * .8f, hold = 8 + params[4].value * .8f;
        d->PathLineTo(at(0, h));
        d->PathLineTo(at(attack, 181));
        d->PathLineTo(at(attack + hold, 181));
        d->PathLineTo(at(attack + hold + std::round(params[3].value * .47f), h));
        d->PathStroke(sheetFaint, 0, 1);
        finishPlot();
        d->AddRectFilled(at(414, 0), at(428, h), IM_COL32(27, 27, 30, 255), 3);
        if (reduction(db) > 0)
            d->AddRectFilled(at(414, 0), at(428, std::round(std::min(h, h * reduction(db) / 16))), color, 3);
        note(408, 206, "GR");
        return;
    }
    else if (id == fxGate)
    {
        float x = std::round(w * (1 + params[0].value / 96));
        float y = std::round(-h * (params[0].value + params[3].value) / 96);
        float low = std::round(w * (1 + (params[0].value + params[1].value) / 96));
        float base = -h * params[2].value / 96;
        d->AddRectFilled(at(low, 0), at(x, h), sheetFill(color, .14f));
        d->PathLineTo(at(0, base));
        d->PathLineTo(at(x, base));
        d->PathLineTo(at(x, y));
        d->PathLineTo(at(w, -h * params[3].value / 96));
        d->PathStroke(color, 0, 2.5f);
        if (point(0, x, y))
            assign(params[0], 96 * (mx / w - 1));
        if (point(1, std::max(1.f, low), std::clamp(base - 10, 6.f, h - 10)))
            assign(params[1], 96 * (mx / w - 1) - params[0].value);
        note(std::min(x + 8, w - CalcTextSize("threshold and hysteresis").x - 6), 16, "threshold and hysteresis");
    }
    else if (id == fxReverb)
    {
        float delay = params[0].value, decay = std::max(.001f, params[1].value);
        float span = std::max(2.f, delay + decay + .05f), start = w * delay / span;
        float damping = std::max(.001f, 1 - params[2].value);
        auto envelope = [&](float t, float factor) {
            return std::round(h - 196 * std::pow(.001f, t / (decay * factor)));
        };
        // Fill once, then stroke the whole decay. Adjacent antialiased quads
        // leave seams in this translucent area.
        float onset = std::round(start);
        ImVec2 decayPath[64] = {at(0, h), at(onset, h), at(onset, 14)};
        int count = 3;
        for (int j = 1; j <= 60 && start + w * j / 60 <= w; ++j)
        {
            float y = envelope(span * j / 60, 1);
            decayPath[count++] = at(std::round(start + w * j / 60), y);
            if (y >= h)
                break;
        }
        if (decayPath[count - 1].y < origin.y + h)
            decayPath[count++] = at(w, h);
        d->AddConcavePolyFilled(decayPath + 1, count - 1, sheetFill(color, .22f));
        if (decayPath[count - 1].x < origin.x + w)
            decayPath[count++] = at(w, h);
        // Stroke the closing edge separately. A decay tangent to the floor
        // otherwise creates a 180 degree join and loses its baseline.
        d->AddPolyline(decayPath, count, color, 0, 2);
        d->AddRectFilled(at(0, h - 1), at(w, h), color);
        if (params[2].value != 0)
        {
            ImVec2 prev = at(onset, h);
            float phase = 0;
            for (int j = 0; j <= 60 && start + w * j / 60 <= w; ++j)
            {
                ImVec2 p = at(j ? std::round(start + w * j / 60) : onset, envelope(span * j / 60, damping));
                phase = dash(prev, p, lightGold, 4, 1, phase);
                prev = p;
            }
        }
        float end = std::round(start + w * decay / span), dx = std::round(start + w * .15f);
        float dy = envelope(span * .15f, damping);
        if (point(0, std::round(start), 14))
            assign(params[0], mx * span / w);
        if (point(1, end, h - 2))
            assign(params[1], mx * span / w - delay);
        if (point(2, dx, dy, lightGold))
            assign(params[2], 1 - span * .15f * std::log(.001f) /
                                      (decay * std::log(std::clamp((h - my) / 196, .00001f, .99999f))));
        note(start + 10, 18, "pre-delay");
        note(end - 30, 196, "-60 dB");
        note(110, 116, "damping", tint(lightGold, .8f));
    }
    else if (id == fxDelay)
    {
        float span = std::max(800.f, params[0].value * 2.15f), step = (w - 24) * params[0].value / span;
        float feedback = params[1].value;
        d->AddRectFilled(at(9, 14), at(15, h), muted, 2);
        for (int j = 0; j < 64 && 12 + (j + 1) * step < w; ++j)
        {
            float height = std::round(196 * std::pow(feedback, float(j)));
            if (height < 1)
                break;
            float x = std::round(12 + (j + 1) * step);
            d->AddRectFilled(at(x - 3, h - height), at(x + 3, h), j ? sheetFill(color, .75f) : color, 2);
        }
        for (int j = 0; j < 4; ++j)
        {
            String tickLabel = number(span * j / 4, "%.0f");
            float labelX = 15 + std::nearbyint((w - 24) * j / 4);
            float nextBar = 12 + step * std::ceil((labelX - 12) / std::max(step, 1.f));
            if (j && nextBar - labelX < CalcTextSize(tickLabel.c_str()).x + 1 && nextBar > labelX + 12)
                labelX = nextBar - CalcTextSize(tickLabel.c_str()).x - 5;
            note(labelX, 206, tickLabel, sheetFaint);
        }
        float x = std::round(12 + step), x2 = std::round(12 + 2 * step), y = h - std::round(196 * feedback);
        if (point(0, x, 14))
            assign(params[0], (mx - 12) * span / (w - 24));
        dash(at(x, 14), at(x2, y), color, 3);
        if (point(1, x2, y))
            assign(params[1], (h - my) / 196);
        note(x + 10, 18, "time");
        note(x2 + 10, y, "feedback");
    }
    else if (id == fxLowpass || id == fxBandpass || id == fxLfeLowpass)
    {
        const int rate = audio.rate ? audio.rate : 48000;
        if (id != 10 && (demo || (!signal.spectrum.empty() && signal.length > 0)))
        {
            const auto *frame =
                demo ? nullptr
                     : &signal
                            .spectrum[std::min(signal.spectrum.size() - 1,
                                               size_t(std::max(cursor, 0.f) / signal.length * signal.spectrum.size()))];
            // 1 sample per pixel column; spectrum bins come from the analysed frame itself.
            const int samples = std::max(2, int(std::ceil(w)));
            std::vector<ImVec2> area(static_cast<size_t>(samples));
            for (int j = 0; j < samples; ++j)
            {
                float u = j / float(samples - 1);
                float level;
                if (frame)
                {
                    const int last = int(frame->size()) - 1;
                    float bin = u * last;
                    int k = std::min(int(bin), last - 1);
                    level = std::lerp((*frame)[k], (*frame)[k + 1], bin - k);
                }
                else
                    level = sheetExampleLevel(false, int(std::lround(u * 199)));
                area[j] = at(tenth(w * u), h * (1 - std::clamp(level, 0.f, 1.f)));
            }
            sheetEnvelope(d, area.data(), samples, origin.y + h, false, sheetFill(gold, .07f));
        }
        // Quarter-pixel coverage on the long horizontal parts of the passband and floor.
        auto trace = [&](const Filter &filter, float scale, ImU32 col, float weight = 2.5f) {
            // 1 sample per pixel column across the plot width.
            const int samples = std::max(2, int(std::ceil(w)));
            for (int j = 0; j < samples; ++j)
            {
                float u = j / float(samples - 1);
                float db = filter.magnitude(hzAt(u), rate);
                // The band-pass display expands the skirts and softens the peak.
                // Keep the true center and floor and use the live filter coefficients.
                if (id == fxBandpass)
                    db = -10 * std::log10(1 + .28f * .28f * (std::pow(10.f, -db / 10) - 1));
                float y = h / 2 - scale * db;
                d->PathLineTo(at(tenth(w * u), tenth(std::clamp(y, 2.f, h - 2))));
            }
            d->PathStroke(col, 0, weight);
        };
        float freq = params[0].value, x = std::round(w * xAt(freq));
        Filter low({freq, 0, .7071f, 400, 2}, rate);
        if (IsItemHovered() && !IsItemActive())
        {
            float hz = hzAt(mx / w);
            if (id == fxLowpass)
            {
                Filter high({sheetEffects[fxHighpass].params[0].value, 0, .7071f, 400, 1}, rate);
                SetTooltip("%.0f Hz   Low-pass %.1f dB   High-pass %.1f dB", hz, low.magnitude(hz, rate),
                           high.magnitude(hz, rate));
            }
            else
            {
                float db = id == fxBandpass ? Filter({freq, 0, .7071f, params[1].value, 3}, rate).magnitude(hz, rate)
                                   : std::round(params[1].value) * low.magnitude(hz, rate);
                SetTooltip("%.0f Hz   %.1f dB", hz, db);
            }
        }
        if (id == fxLfeLowpass)
        {
            float n = std::round(params[1].value);
            for (int j = 1; j <= 8; ++j)
                trace(low, h * .009625f * j, j == n ? color : tint(color, .18f), j == n ? 2.5f : 1.f);
            float y = std::round(h / 2 - 2 * n * low.magnitude(freq, rate));
            if (point(0, x, y))
            {
                assign(params[0], hzAt(mx / w));
                assign(params[1], std::round((my - h / 2) / 6));
            }
            note(x + 10, y - 8, "drag up or down for iterations");
        }
        else
        {
            if (id == fxLowpass)
            {
                auto &high = sheetEffects[fxHighpass].params[0];
                trace(low, h * .0154f, color);
                trace(Filter({high.value, 0, .7071f, 400, 1}, rate), h * .0154f, sheetYellow);
                if (point(1, std::round(w * xAt(high.value)), h / 2, sheetYellow))
                    assign(high, hzAt(mx / w));
            }
            else
            {
                trace(Filter({freq, 0, .7071f, params[1].value, 3}, rate), h * .0154f, color);
            }
            if (point(0, x, h / 2))
                assign(params[0], hzAt(mx / w));
        }
    }
    else if (id == fxConvolver)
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
        const bool exampleIR = demo && (fx.impulse.empty() || !captureLevels.empty());
        const String file = exampleIR ? "hall_large.wav" : fx.impulse.substr(fx.impulse.find_last_of("/\\") + 1);
        if (exampleIR || (!ir.pcm.empty() && fx.impulse == impulsePath))
        {
            ImVec2 area[plotWidth];
            const int bins = exampleIR ? 200 : int(w);
            for (int j = 0; j < bins; ++j)
            {
                float radius = 0;
                if (exampleIR)
                    radius = sheetExampleLevel(true, j);
                else
                    for (int k = 0; k < 32; ++k)
                        radius = std::max(radius, std::abs(ir.sample(ir.length * (j + k / 32.f) / bins)));
                area[j] = at(tenth(w * j / (bins - 1)), 105 - 85 * radius);
            }
            sheetEnvelope(d, area, bins, origin.y + h / 2, true, sheetFill(color, .6f));
        }
        float y = std::clamp(14 - trim->value, 2.f, h - 2);
        dash(at(0, y), at(w, y), color);
        if (point(0, std::round(.85f * w), y))
            assign(*trim, 14 - my);
        note(8, 14,
             exampleIR             ? file + " 2.8 s 48 kHz"
             : fx.impulse.empty()  ? "Select an impulse WAV"
             : impulseRead.valid() ? "Loading"
             : !ir.error.empty()   ? ir.error
                                   : file + number(ir.length, " %.1f s") + number(ir.rate / 1000.f, " %g kHz"));
    }
    else if (id == fxFlanger || id == fxChorus)
    {
        bool chorus = id == fxChorus;
        auto &rate = params[int(chorus)], &depth = params[1 + int(chorus)];
        float mid = chorus ? 105 + params[0].value * 1.05f : 105;
        float amplitude = depth.value * 126, seconds = (chorus ? 2.f : 3.f) / 11;
        d->AddRectFilled(at(0, mid - amplitude), at(w, mid + amplitude), sheetFill(color, .08f));
        if (chorus)
        {
            dash(at(0, mid), at(w, mid), lightGold);
            note(8, mid - 6, number(params[0].value, "delay %.0f ms"), lightGold);
        }
        float cycles = rate.value * seconds;
        for (int j = 0; j <= w; j += 3)
            d->PathLineTo(at(float(j), tenth(mid - amplitude * std::sin(6.2831853f * cycles * j / w))));
        d->PathStroke(color, 0, 2.4f);
        float period = w / std::max(1.02f, cycles);
        if (point(0, std::round(period), mid))
            assign(rate, w / (seconds * std::max(1.f, mx)));
        if (point(1, std::round(period / 4), mid - amplitude))
            assign(depth, (mid - my) / 126);
        note(period + 10, mid + 16, "rate");
        note(period / 4 + 10, mid - amplitude + 4, "depth");
    }
    else if (id == fxWaveshaper)
    {
        // Expand the knee horizontally and the rail vertically. Apply the
        // inverse scales on drag; the rack always receives linear amplitudes.
        float x = std::round(w / 2 * (1 + std::pow(params[0].value, 1.56f)));
        float midGain = params[2].value;
        float y = std::round(105 - (midGain > 0 ? 63 + 42 * midGain / params[2].hi : 63 * linear(midGain)));
        float rail = std::round(105 * (1 - std::pow(params[1].value, .25f)));
        dash(at(0, h), at(w, 0), sheetLine, 3);
        d->PathLineTo(at(w / 2, 105));
        d->PathLineTo(at(x, y));
        d->PathLineTo(at(w, rail));
        d->PathStroke(color, 0, 2.4f);
        if (point(0, x, y))
            assign(params[0], std::pow(std::max(0.f, mx * 2 / w - 1), 1 / 1.56f));
        if (point(1, w, rail))
            assign(params[1], std::pow(std::max(0.f, 1 - my / 105), 4.f));
        if (fx.negative)
        {
            float phase = dash(at(w / 2, 105), at(w - x, h - y), tint(color, .5f), 5, 2);
            dash(at(w - x, h - y), at(0, h - rail), tint(color, .5f), 5, 2, phase);
            if (point(2, w - x, h - y))
                assign(params[2],
                       my > 168 ? (my - 168) * params[2].hi / 42 : 20 * std::log10(std::max(.00001f, (my - 105) / 63)));
        }
        note(x + 10, y + 7, "midpoint");
        note(w - 40, rail + 18, "rail");
    }
    else if (id == fxGainBlock)
    {
        auto &gain = params[0];
        for (int j = 0; j < 4; ++j)
        {
            float level = demo && captureLevels.empty() ? (j % 2 ? .7462f : .82f) : meterLevel("", j % 2);
            if (j >= 2)
                level *= linear(gain.value);
            float x = 30.f * (1 + j);
            // Display stereo input and output on the same dB scale.
            float db = 20 * std::log10(std::max(level, 1e-8f));
            float height = std::round(std::clamp((db + 13.68f) * 9.375f, 0.f, h));
            if (height > 0)
                d->AddRectFilled(at(x, h - height), at(x + 18, h), j < 2 ? sheetFaint : color, 2.55f);
        }
        note(30, 16, "in");
        note(90, 16, "out");
        // Use the rack fader's expanded range above -24 dB.
        float u = gain.value < -24 ? .2f * (gain.value - gain.lo) / (-24 - gain.lo)
                                   : .2f + .8f * (gain.value + 24) / (gain.hi + 24);
        float x = 200 + std::round(212 * u);
        d->AddRectFilled(at(200, 101), at(412, 109), sheetLine, 4);
        d->AddRectFilled(at(200, 101), at(x, 109), color, 4);
        if (point(0, x, 105))
        {
            float t = (mx - 200) / 212;
            assign(gain, t < .2f ? std::lerp(gain.lo, -24.f, t / .2f) : std::lerp(-24.f, gain.hi, (t - .2f) / .8f));
        }
        ui::push_font_mono();
        note(200, 89, number(gain.value, "%+.1f dB"), ink);
        ui::pop_font();
    }
    finishPlot();
}

void sheetFields(int id, ImVec2 pos, Param *trim)
{
    using namespace ImGui;
    auto &fx = sheetEffects[id];
    const bool compact = id == fxGate || id == fxCompress;
    enum class Scale
    {
        Native,
        Depth,
        Decibels
    };
    auto displayed = [](float v, Scale scale) {
        if (scale == Scale::Depth)
            return v * 400;
        if (scale == Scale::Decibels)
            return 20 * std::log10(std::max(linear(-96), v));
        return v;
    };
    struct Field
    {
        String caption, value;
        Param *param;
        bool *toggle;
        float width, x;
        int row;
        bool mono;
        String unit;
        Scale scale;
    };
    std::vector<Field> fields;
    float x = 0, line = GetFontSize();
    int row = 0;
    auto field = [&](String caption, String value, Param *param, bool *flag = nullptr, Scale scale = Scale::Native) {
        String unit;
        if ((param || id == fxGate) && value.find(' ') != String::npos)
        {
            auto split = value.find(' ');
            unit = value.substr(split + 1);
            value.resize(split);
        }
        float unitWidth = unit.empty() ? 0 : 3 + CalcTextSize(unit.c_str()).x;
        float width = CalcTextSize(caption.c_str()).x;
        // File names use the body face so Gain stays adjacent to the file.
        // Leave a slot for its full range even with long user-supplied names.
        const bool filename = id == fxConvolver && !param;
        const bool mono = !compact && !filename;
        if (mono)
            ui::push_font_mono();
        line = std::max(line, GetFontSize());
        width = std::max(width, CalcTextSize(value.c_str()).x + unitWidth);
        if (mono)
            ui::pop_font();
        if (filename)
            width = std::min(width, 340.f);
        if ((x + width > 440 || (id == fxCompress && flag && row == 0)) && x > 0)
        {
            ++row;
            x = 0;
        }
        fields.push_back({caption, value, param, flag, width, x, row, mono, unit, scale});
        // Leave room between fields at the kit's minimum label width.
        x += width + (filename ? 16 : compact ? 3 : 6);
    };
    auto numeric = [&](Param &p, String caption = {}) {
        String name = p.name, format = "%.2f";
        if (name.ends_with(" Hz"))
            format = "%.0f Hz";
        if (name.ends_with(" ms"))
            format = "%.0f ms";
        if (name.ends_with(" dB"))
            format = id == fxGainBlock ? "%+.1f dB" : p.value > 0 ? "%+.0f dB" : "%.0f dB";
        if (name.ends_with(" s"))
            format = "%.2f s";
        if (name == "Iterations")
            format = "%.0f";
        if (name == "Ratio")
            format = "%.1f";
        if (caption.empty())
            caption = name.substr(0, name.rfind(' '));
        Scale scale = Scale::Native;
        if (name == "Depth")
        {
            scale = Scale::Depth;
            format = "%.0f";
        }
        else if (id == fxWaveshaper && (name == "Midpoint" || name == "Rail"))
        {
            scale = Scale::Decibels;
            format = "%.0f dB";
        }
        field(caption, number(displayed(p.value, scale), format.c_str()), &p, nullptr, scale);
    };
    if (id == fxLowpass)
    {
        numeric(fx.params[0], "Low-pass cutoff");
        numeric(sheetEffects[fxHighpass].params[0], "High-pass cutoff");
    }
    else if (id == fxConvolver)
    {
        String file = fx.impulse.substr(fx.impulse.find_last_of("/\\") + 1);
        if (file.empty() && sheetDemo())
            file = "hall_large.wav";
        field("Impulse", file.empty() ? "Select WAV" : file, nullptr);
        numeric(*trim, "Gain");
    }
    else if (id == fxEq)
    {
        // Retain every EQ band even though the reference sheet stops at Gain.
        int j = 0;
        for (auto &b : fx.curve().bands)
        {
            if (j % 3)
                SameLine();
            PushID(j);
            knob("Hz", b.hz, 20, 24000, 86, hue(j), "Hz", true);
            PopID();
            ++j;
        }
        return;
    }
    else
    {
        for (int j = 0; j < int(fx.params.size()); ++j)
        {
            if (id == fxCompress && j == 6)
                numeric(*trim);
            int k = j;
            if ((id == fxWaveshaper && (j == 1 || j == 2)) || (id == fxChorus && j < 2))
                k = (id == fxWaveshaper ? 3 : 1) - j;
            numeric(fx.params[k], id == fxGainBlock ? "Gain" : "");
        }
        // The gate detector uses the current sample. Its side chain is switched in the header.
        if (id == fxGate)
            field("Lookahead", "0 ms", nullptr);
        if (id == fxChorus)
            field("Feedback", sheetDemo() ? "0.30" : "0.00", nullptr);
        if (id == fxCompress)
            field("Side chain", fx.side ? "Voice" : "Off", nullptr, &fx.side);
        if (id == fxWaveshaper)
            field("Negative", fx.negative ? "On" : "Off", nullptr, &fx.negative);
    }
    // The compressor reserves its second line for the side chain. Spread the
    // other fields across the first line using the current UI font metrics.
    if (compact)
    {
        for (int r = 0; r <= row; ++r)
        {
            float used = 0;
            int count = 0;
            for (auto &f : fields)
                if (f.row == r)
                {
                    used += f.width;
                    ++count;
                }
            float gap = std::min(16.f, (424 - used) / std::max(1, count - 1));
            x = 0;
            for (auto &f : fields)
                if (f.row == r)
                {
                    f.x = x;
                    x += f.width + std::max(3.f, gap);
                }
        }
    }
    const float leading = std::round(line * .74f);
    const float height = 2 * leading + 1;
    const float stride = std::max(height, id == fxGate ? 32.f : 44.f);
    for (auto &f : fields)
    {
        PushID(f.caption.c_str());
        ImVec2 p{pos.x + 13 + f.x, pos.y + 319 - height - (row - f.row) * stride};
        SetCursorScreenPos(p);
        float width = std::min(f.width, 440.f);
        bool clicked = InvisibleButton("field", {width, height});
        if (f.toggle && clicked)
            *f.toggle = !*f.toggle;
        if (f.param)
        {
            auto &v = *f.param;
            if (IsItemActive() && IsMouseDragging(0, 0))
            {
                bool logarithmic = v.lo == 20;
                float u = logarithmic ? xAt(v.value) : (v.value - v.lo) / (v.hi - v.lo);
                u = std::clamp(u - GetIO().MouseDelta.y * (GetIO().KeyShift ? .001f : .006f), 0.f, 1.f);
                v.value = logarithmic ? hzAt(u) : std::lerp(v.lo, v.hi, u);
            }
            if (IsItemHovered())
            {
                SetMouseCursor(ImGuiMouseCursor_ResizeNS);
                if (IsMouseDoubleClicked(0))
                    OpenPopup("type");
                else if (!IsItemActive())
                    SetTooltip("%s   %.2f%s", v.name, displayed(v.value, f.scale),
                               f.scale == Scale::Decibels ? " dB" : "");
            }
            if (BeginPopup("type"))
            {
                if (IsWindowAppearing())
                    SetKeyboardFocusHere();
                SetNextItemWidth(130);
                float input = displayed(v.value, f.scale);
                String label = f.scale == Scale::Decibels ? f.caption + " dB" : v.name;
                if (InputFloat(label.c_str(), &input, 0, 0, "%.3f"))
                {
                    if (f.scale == Scale::Depth)
                        input /= 400;
                    else if (f.scale == Scale::Decibels)
                        input = input <= -96 ? 0 : linear(input);
                    v.value = std::clamp(input, v.lo, v.hi);
                }
                if (IsKeyPressed(ImGuiKey_Enter, false) || IsKeyPressed(ImGuiKey_KeypadEnter, false))
                    CloseCurrentPopup();
                EndPopup();
            }
        }
        else if (id == fxGate || id == fxChorus)
        {
            if (IsItemHovered())
                SetTooltip("%s", id == fxGate       ? "Gate lookahead is fixed at 0 ms"
                                 : sheetDemo() ? "Example feedback. Live chorus uses 0"
                                               : "Chorus feedback is fixed at 0");
        }
        else if (!f.toggle)
        {
            if (IsItemHovered() && !fx.impulse.empty())
                SetTooltip("%s", fx.impulse.c_str());
            if (clicked)
                OpenPopup("impulse");
            if (BeginPopup("impulse"))
            {
                if (IsWindowAppearing())
                    SetKeyboardFocusHere();
                SetNextItemWidth(360);
                if (InputTextWithHint("##impulse", "Impulse WAV", &fx.impulse, ImGuiInputTextFlags_EnterReturnsTrue))
                    CloseCurrentPopup();
                EndPopup();
            }
        }
        bool hover = IsItemHovered() || IsItemActive();
        if (f.mono)
            ui::push_font_mono();
        float unitX = CalcTextSize(f.value.c_str()).x + 3;
        labelAt(p, width, line, f.value, hover ? lightGold : ink);
        if (f.mono)
            ui::pop_font();
        if (!f.unit.empty())
            labelAt({p.x + unitX, p.y + 1}, width - unitX + 1, line, f.unit, hover ? lightGold : ink);
        labelAt({p.x, p.y + leading}, width, GetFontSize(), f.caption, muted);
        PopID();
    }
}

void sheetCard(int id, ImVec2 pos)
{
    using namespace ImGui;
    auto &fx = sheetEffects[id];
    const bool pair = id == fxLowpass;
    Effect *gain = id == fxCompress ? &sheetEffects[library.size()] : id == fxConvolver ? &sheetEffects.back() : nullptr;
    Param *trim = gain ? &gain->params[0] : nullptr;
    const auto color = sheetColor(id);
    const float header = id == fxCompress ? 20.f : 30.f;
    auto at = [&](float x, float y) {
        return ImVec2(pos.x + x, pos.y + y);
    };
    auto d = GetWindowDrawList();
    constexpr ImU32 paper = IM_COL32(19, 19, 21, 255);
    d->AddRectFilled(pos, at(462, 330), paper, 8);
    ImU32 titleColor = sheetFill(color, 34.f / 255, paper, true);
    d->AddRectFilled(pos, at(462, header + 1), titleColor, 8, ImDrawFlags_RoundCornersTop);
    d->AddRect(pos, at(462, 330), sheetLine, 8);
    const char *title = id == fxCompress    ? "Compressor"
                        : id == fxGainBlock  ? "Gain"
                        : pair     ? "Low-pass and High-pass"
                        : id == fxBandpass  ? "Band-pass"
                        : id == fxLfeLowpass ? "LFE low-pass"
                        : id == fxConvolver ? "Convolution"
                                   : fx.name.c_str();
    float mid = 1 + header / 2;
    d->AddRectFilled(at(11, mid - 6), at(24, mid + 7), color, 2.55f);
    const ImVec2 check[] = {at(14.4f, mid + .8f), at(16.25f, mid + 2.7f), at(20.6f, mid - 1.7f)};
    d->AddPolyline(check, 3, IM_COL32(17, 17, 17, 255), 0, .875f);
    float titleWidth = CalcTextSize(title).x;
    auto insert = [&](int index, float left, float right) {
        SetCursorScreenPos(at(left, 1));
        PushID(index);
        bool extra = trim && trim->value != 0;
        if (InvisibleButton("add", {right - left, header}))
        {
            if (extra && channel().current().fx.size() >= 7)
                notice = "Effect and output gain need 2 free slots.";
            else
            {
                addEffect(index, &sheetEffects[index]);
                if (extra)
                {
                    int slot = channel().slot;
                    addEffect(fxGainBlock, gain);
                    channel().slot = slot;
                }
            }
        }
        if (index == fxCompress)
            RSR_TUT_TARGET("reaudition.mix.library_compress");
        if (index == fxDelay)
            RSR_TUT_TARGET("reaudition.mix.library_delay");
        if (index == fxEq)
            RSR_TUT_TARGET("reaudition.mix.library_eq");
        if (IsItemHovered())
        {
            SetTooltip("Add %s%s", sheetEffects[index].name.c_str(), extra ? " and Gain" : "");
            d->AddRectFilled(at(left, 1), at(right, header + 1), tint(color, .12f), 4);
        }
        PopID();
    };
    if (pair)
    {
        float split = 32 + CalcTextSize("Low-pass and ").x;
        insert(fxLowpass, 8, split);
        insert(fxHighpass, split, 34 + titleWidth);
    }
    else
        insert(id, 8, 34 + titleWidth);
    labelAt(at(32, 1), titleWidth + 1, header, title, ink);
    float x = 43 + titleWidth, size = CalcTextSize("Default").x + 38;
    SetCursorScreenPos(at(x, mid - 10));
    if (InvisibleButton("reset", {size, 20}))
    {
        fx = library[id];
        if (pair)
            sheetEffects[fxHighpass] = library[fxHighpass];
        if (trim)
            trim->value = 0;
    }
    if (id == fxCompress)
        RSR_TUT_TARGET("reaudition.mix.library_default");
    d->AddRectFilled(at(x, mid - 10), at(x + size, mid + 10), tint(sheetBlack, IsItemHovered() ? .85f : .53f), 4);
    if (IsItemHovered())
        SetTooltip("Restore defaults");
    const ImVec2 chevron[] = {at(x + 8.5f, mid - 1.25f), at(x + 11, mid + 1.25f), at(x + 13.5f, mid - 1.25f)};
    d->AddPolyline(chevron, 3, muted, 0, .875f);
    labelAt(at(x + 18, mid - 10), size - 38, 20, "Default", muted);
    const float save = x + size - 11.5f;
    auto iconPoint = [&](float u, float v) {
        return at(save + (u - 8) * 11 / 16, mid + (v - 8) * 11 / 16);
    };
    const ImVec2 outline[] = {iconPoint(2.5f, 2.5f), iconPoint(11.5f, 2.5f), iconPoint(13.5f, 4.5f),
                              iconPoint(13.5f, 13.5f), iconPoint(2.5f, 13.5f)};
    const ImVec2 diskSlot[] = {iconPoint(5, 2.5f), iconPoint(5, 6), iconPoint(10, 6), iconPoint(10, 2.5f)};
    const ImVec2 diskLabel[] = {iconPoint(5, 13.5f), iconPoint(5, 9.5f), iconPoint(11, 9.5f), iconPoint(11, 13.5f)};
    d->AddPolyline(outline, 5, muted, ImDrawFlags_Closed, .96f);
    d->AddPolyline(diskSlot, 4, muted, 0, .96f);
    d->AddPolyline(diskLabel, 4, muted, 0, .96f);
    if (id == fxGate && (fx.side || sheetTools || IsMouseHoveringRect(at(0, 0), at(462, 330))))
    {
        SetCursorScreenPos(at(x + size + 10, 1));
        if (pick("Side chain", fx.side, 0, Icon::None, header))
            fx.side = !fx.side;
    }
    labelAt(at(x + size + 5, 1), 446 - x - size, header,
            pair      ? "Lowpass Highpass"
            : id == fxWaveshaper ? "GainBlock"
            : id == fxGainBlock ? "Gain"
                      : fx.name,
            tint(color, .7f), 1);
    auto origin = at(11, header + 9);
    if (id == fxEq)
    {
        SetCursorScreenPos(origin);
        BeginChild("eq editor", {440, 286});
        plot(fx, 205, true, true);
        sheetFields(id, pos, nullptr);
        EndChild();
    }
    else
    {
        sheetPlot(id, origin, trim);
        sheetFields(id, pos, trim);
    }
}

void effectSheet()
{
    using namespace ImGui;
    if (sheetEffects.empty())
        sheetEffects = library;
    if (sheetEffects.size() == library.size())
    {
        // Make-up and impulse gain are independent GainBlock inserts in Miles.
        for (int i = 0; i < 2; ++i)
        {
            sheetEffects.push_back(library[fxGainBlock]);
            sheetEffects.back().params[0].value = 0;
        }
        if (sheetDemo())
        {
            if (captureLevels.empty())
            {
                sheetEffects[fxDelay].params[1].value = .35f;
                sheetEffects[fxLfeLowpass].params[1].value = 4;
            }
            sheetEffects[library.size()].params[0].value = 3;
            sheetEffects.back().params[0].value = -6;
            sheetEffects[fxGate].params[6].value = 10;
            sheetEffects[fxCompress].side = true;
            sheetEffects[fxWaveshaper].negative = true;
            sheetEffects[fxWaveshaper].params[0].value = linear(-6);
            sheetEffects[fxWaveshaper].params[1].value = linear(-6);
            sheetEffects[fxWaveshaper].params[2].value = 0;
            sheetEffects[fxDelay].params[2].value = 0;
            sheetEffects[fxChorus].params[1].value = 11;
        }
    }
    // Only the standalone sheet owns the space below the ribbon. The mixer
    // shelf and project tools continue to use their existing child layout.
    const bool standalone = !mix && tab == 3 && !sheetTools && !commands && notice.empty() &&
                            drawer == Drawer::Closed && GetCursorPosY() <= GetStyle().WindowPadding.y + 1;
    if (standalone)
    {
        auto *host = GetCurrentWindow()->RootWindow;
        const auto *viewport = GetWindowViewport();
        float bottom = viewport->Pos.y + viewport->Size.y;
        float statusTop = host->Pos.y + host->Size.y;
        // Reveal the shell status controls from the bottom edge.
        auto *showStatus = GetStateStorage()->GetBoolRef(GetID("show status"), false);
        *showStatus = GetIO().MousePos.y >= (*showStatus ? statusTop : bottom - 2);
        if (*showStatus || !busy.empty())
            bottom = statusTop;
        SetNextWindowPos(host->Pos);
        SetNextWindowSize({host->Size.x, bottom - host->Pos.y});
        PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
        PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.f);
        PushStyleVar(ImGuiStyleVar_WindowRounding, 0.f);
        PushStyleColor(ImGuiCol_WindowBg, sheetBlack);
        bool visible = Begin("##ReVerberate effect sheet", nullptr,
                             ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoMove |
                                 ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing |
                                 ImGuiWindowFlags_NoScrollWithMouse);
        PopStyleColor();
        PopStyleVar(3);
        // The shell can refocus its workspace for several frames after a module switch.
        // Keep only that host behind the sheet, leaving popups above both.
        if (IsWindowAbove(host, GetCurrentWindow()))
            BringWindowToDisplayBehind(host, GetCurrentWindow());
        if (!visible)
        {
            End();
            return;
        }
    }
    auto d = GetWindowDrawList();
    auto p = GetCursorScreenPos();
    float width = GetContentRegionAvail().x;
    const float inset = standalone ? 14.f : 0.f;
    auto at = [&](float x, float y) {
        return ImVec2(p.x + x, p.y + y);
    };
    d->AddRectFilled(p, at(width, 36), IM_COL32(14, 14, 16, 255));
    d->AddLine(at(0, 35), at(width, 35), grid);
    p.x += inset;
    width -= 2 * inset;
    SetCursorScreenPos(at(0, 7));
    if (InvisibleButton("sheet tools", {22, 22}))
        sheetTools = !sheetTools;
    d->AddRectFilled(at(0, 7), at(22, 29), IsItemHovered() ? lightGold : gold, 5);
    if (IsItemHovered())
        SetTooltip("Project and rack controls");
    ui::push_font_semibold();
    labelAt(at(0, 7), 22, 22, "R", sheetBlack, .5f);
    ui::pop_font();
    const char *title = "ReAudition effect editors";
    float x = 48 + CalcTextSize(title).x;
    bool focus = GetIO().KeyCtrl && IsKeyPressed(ImGuiKey_F);
    if (focus)
        rsr::keys::claim_chord(ImGuiMod_Ctrl | ImGuiKey_F);
    const bool tools = sheetTools || !search.empty() || IsMouseHoveringRect(p, at(width, 36)) ||
                       GetActiveID() == GetID("##findFx") || focus;
    labelAt(at(38, 0), width - (tools ? 342 : 76), 35, title, ink);
    if (tools)
    {
        SetCursorScreenPos(at(std::max(28.f, width - 298), 3));
        if (focus)
            SetKeyboardFocusHere();
        SetNextItemWidth(std::clamp(width - 108, 48.f, 216.f));
        InputTextWithHint("##findFx", "Filter effects", &search);
        RSR_TUT_STRING("reaudition.mix.library_filter", &search);
        SameLine();
        if (pick("Close"))
            sheet = false;
    }
    if (!GetIO().WantTextInput && IsKeyPressed(ImGuiKey_Escape) && !IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup))
        sheet = false;
    if (width > 800)
        labelAt(at(x, 0), width - x - 305, 35, "every handle maps to 1 Miles parameter", muted);
    if (!tools)
    {
        const char *hints[] = {"Drag to edit", "Double-click to type", "Live while auditioning"};
        float hintWidth = -10;
        for (auto s : hints)
            hintWidth += CalcTextSize(s).x + 26;
        x = width >= 1880 ? width - hintWidth : 1539;
        for (auto s : hints)
        {
            float size = CalcTextSize(s).x + 16;
            d->AddRectFilled(at(x, 8), at(x + size, 28), IM_COL32(24, 24, 27, 255), 10);
            labelAt(at(x, 8), size, 20, s, muted, .5f);
            x += size + 10;
        }
    }
    SetCursorScreenPos(at(-inset, 36));
    PushStyleColor(ImGuiCol_ChildBg, sheetBlack);
    PushStyleColor(ImGuiCol_ScrollbarBg, sheetBlack);
    PushStyleColor(ImGuiCol_ScrollbarGrab, trackColor);
    ImGuiWindowFlags scroll = ImGuiWindowFlags_HorizontalScrollbar;
    // Keep wheel and Shift-wheel scrolling. Show draggable bars on approach.
    if (standalone)
    {
        ImVec2 edge = GetWindowPos();
        edge.x += GetWindowWidth();
        edge.y += GetWindowHeight();
        const auto mouse = GetIO().MousePos;
        auto *showBars = GetStateStorage()->GetBoolRef(GetID("show scrollbars"), false);
        if (!IsMouseDown(0))
            *showBars = mouse.x >= edge.x - 12 || mouse.y >= edge.y - 12;
        if (!*showBars)
            scroll |= ImGuiWindowFlags_NoScrollbar;
    }
    if (BeginChild("effect library", {0, 0}, 0, scroll))
    {
        RSR_TUT_TARGET_WINDOW("reaudition.mix.library");
        auto start = GetCursorScreenPos();
        start.x += inset;
        int n = 0;
        // Card order; High-pass shares the Low-pass card, and EQ comes last.
        const int order[] = {fxCompress, fxGate,      fxReverb,  fxDelay,      fxLowpass, fxBandpass, fxLfeLowpass,
                             fxConvolver, fxFlanger, fxChorus, fxWaveshaper, fxGainBlock, fxEq};
        constexpr int cards = int(std::size(order));
        for (int id : order)
        {
            if (!matches(sheetEffects[id].name, search) && !(id == fxLowpass && matches(sheetEffects[fxHighpass].name, search)))
                continue;
            float top = 10 + 340.f * (n / 4);
            // The additional EQ editor stays reachable below the reference rows.
            if (standalone && id == fxEq && n == cards - 1)
                top = std::max(top, GetWindowHeight() + 10);
            ImVec2 card{start.x + 472 * (n % 4), start.y + top};
            if (IsRectVisible(card, {card.x + 462, card.y + 330}))
            {
                PushID(id);
                sheetCard(id, card);
                PopID();
            }
            ++n;
        }
        SetCursorScreenPos(start);
        float height = 10 + 340.f * ((n + 3) / 4);
        if (standalone && n == cards)
            height = std::max(height, GetWindowHeight() + 350);
        Dummy({std::min(n, 4) * 472.f + inset, height});
    }
    EndChild();
    PopStyleColor(3);
    if (standalone)
        End();
}
