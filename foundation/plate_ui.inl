#pragma once
/* Drawing shared by the painted module pages (RePlug, ReDeploy): faces sized like CSS, cut plates, CSS gradients,
   stripes, buttons and the caution plate. Every position and size is given in pixels at UI scale 1 or as a screen point.
   Included inside rsr::universal_internal by each page's translation unit, so everything here is inline. */
namespace plate
{
constexpr ImU32 rgb(unsigned v, int alpha = 255)
{
    return IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, alpha);
}
constexpr ImU32 kOrange = rgb(0xff7a1a), kGold = rgb(0xf0bd4a), kInk = rgb(0x1d1e20), kInkDim = rgb(0x4b4c4c),
                kGreen = rgb(0x2e9e63), kRed = rgb(0xe2503f), kWhite = rgb(0xffffff), kBone = rgb(0xe6e1d3),
                kSideText = rgb(0xe2e4e8), kSideDim = rgb(0xa1a8b4), kBay = rgb(0x33383c);
inline float sc()
{
    return ui::met().scale;
}
inline ImDrawList *dl()
{
    return ImGui::GetWindowDrawList();
}
inline ImVec2 at(ImVec2 o, float x, float y)
{
    return {o.x + x * sc(), o.y + y * sc()};
}

enum class Face
{
    Body,
    Semi,
    Mono,
    Saira,
    Stencil
};
inline ImFont *font_of(Face f)
{
    if (f == Face::Saira || f == Face::Stencil)
        return ui::role_font(f == Face::Saira ? ui::FontRole::Brand : ui::FontRole::Sign);
    f == Face::Body ? ui::push_font_small() : f == Face::Semi ? ui::push_font_semibold() : ui::push_font_mono();
    ImFont *font = ImGui::GetFont();
    ui::pop_font();
    return font;
}
/* ImGui sizes a font by ascent to descent, CSS by em: the factor between them, from the font's own tables. */
inline float em_height(ImFont *font)
{
    static std::map<const void *, float> known;
    const auto *source = font->Sources.Size ? font->Sources[0] : nullptr;
    if (!source || !source->FontData)
        return 1;
    if (auto it = known.find(source->FontData); it != known.end())
        return it->second;
    const auto *data = static_cast<const unsigned char *>(source->FontData);
    const size_t size = size_t(source->FontDataSize);
    auto u16 = [&](size_t i) { return i + 2 <= size ? unsigned(data[i] << 8 | data[i + 1]) : 0u; };
    auto u32 = [&](size_t i) { return size_t(u16(i)) << 16 | u16(i + 2); };
    float units = 0, height = 0;
    for (size_t i = 0, n = u16(4); i < n; ++i)
    {
        const size_t row = 12 + i * 16;
        if (row + 16 > size)
            break;
        const std::string_view tag(reinterpret_cast<const char *>(data + row), 4);
        if (tag == "head")
            units = float(u16(u32(row + 8) + 18));
        if (tag == "hhea")
            height = float(short(u16(u32(row + 8) + 4))) - float(short(u16(u32(row + 8) + 6)));
    }
    return known[source->FontData] = units > 0 && height > 0 ? height / units : 1;
}
struct Type
{
    ImFont *font;
    float size; // ImGui size in screen pixels
};
inline Type type(Face f, float px)
{
    ImFont *font = font_of(f);
    return {font, px * em_height(font) * sc()};
}
inline float width(const Type &t, const char *a, const char *b = nullptr)
{
    return t.font->CalcTextSizeA(t.size, FLT_MAX, 0, a, b).x;
}
inline float width(const Type &t, const std::string &s)
{
    return width(t, s.c_str(), s.c_str() + s.size());
}
/* Text centred in a CSS line box whose top is p and height is line (screen pixels). */
inline void text(const Type &t, ImVec2 p, float line, ImU32 c, const std::string &s)
{
    dl()->AddText(t.font, t.size, {std::round(p.x), std::round(p.y + (line - t.size) * .5f)}, c, s.c_str());
}
inline void text_within(const Type &t, ImVec2 p, float line, float maxX, ImU32 c, const std::string &s)
{
    ImGui::PushFont(t.font, t.size);
    ui::text_fit(dl(), {std::round(p.x), std::round(p.y + (line - t.size) * .5f)}, maxX, c, s.c_str());
    ImGui::PopFont();
}
/* Lines no wider than w. Breaks at spaces; a name also breaks after _, / and \ and between its words, and anything
   breaks where it must. */
inline std::vector<std::string> wrap(const Type &t, const std::string &s, float w, bool name = false)
{
    std::vector<std::string> out;
    size_t from = 0, stop = 0, i = 0;
    while (i < s.size())
    {
        size_t next = i + 1;
        while (next < s.size() && (static_cast<unsigned char>(s[next]) & 0xC0) == 0x80)
            ++next;
        if (i > from && width(t, s.c_str() + from, s.c_str() + next) > w)
        {
            const size_t cut = stop > from ? stop : i;
            out.push_back(s.substr(from, cut - from));
            from = cut;
            while (from < s.size() && s[from] == ' ')
                ++from;
            stop = i = from;
            continue;
        }
        const unsigned char last = static_cast<unsigned char>(s[i]);
        i = next;
        if (i < s.size() &&
            (s[i] == ' ' || (name && (last == '_' || last == '\\' || last == '/' ||
                                      (last < 128 && std::islower(last) && s[i] >= 'A' && s[i] <= 'Z')))))
            stop = i;
    }
    if (from < s.size())
        out.push_back(s.substr(from));
    return out;
}

using Points = std::vector<ImVec2>;
/* Rectangle with its top right and bottom left corners cut at 45 degrees. */
inline Points plate_shape(ImVec2 a, ImVec2 b, float topRight, float bottomLeft = 0)
{
    Points p{a};
    if (topRight > 0)
        p.insert(p.end(), {{b.x - topRight, a.y}, {b.x, a.y + topRight}});
    else
        p.push_back({b.x, a.y});
    p.push_back(b);
    if (bottomLeft > 0)
        p.insert(p.end(), {{a.x + bottomLeft, b.y}, {a.x, b.y - bottomLeft}});
    else
        p.push_back({a.x, b.y});
    return p;
}
inline void fill(const Points &p, ImU32 c)
{
    if (p.size() > 2)
        dl()->AddConvexPolyFilled(p.data(), int(p.size()), c);
}
inline void fill(ImVec2 a, ImVec2 b, ImU32 c, float radius = 0)
{
    dl()->AddRectFilled(a, b, c, radius);
}
struct Stop
{
    float t;
    unsigned color;
};
/* CSS linear-gradient(degrees) of the box a..b over a convex shape. Drawn from the last segment to the first, each cut
   at its end where its colour equals the one below, so there are no seams. */
inline void gradient(const Points &shape, ImVec2 a, ImVec2 b, float degrees, const std::vector<Stop> &stops)
{
    const float r = degrees * IM_PI / 180, dx = std::sin(r), dy = -std::cos(r);
    const float length = std::abs((b.x - a.x) * dx) + std::abs((b.y - a.y) * dy);
    const ImVec2 mid{(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    auto along = [&](ImVec2 p) { return ((p.x - mid.x) * dx + (p.y - mid.y) * dy) / std::max(1.f, length) + .5f; };
    for (size_t i = stops.size() - 1; i-- > 0;)
    {
        const auto &from = stops[i], &to = stops[i + 1];
        Points cut;
        if (i + 2 == stops.size())
            cut = shape;
        else
            for (size_t k = 0; k < shape.size(); ++k)
            {
                const ImVec2 p = shape[k], q = shape[(k + 1) % shape.size()];
                const float tp = along(p), tq = along(q);
                if (tp <= to.t)
                    cut.push_back(p);
                if ((tp < to.t && tq > to.t) || (tp > to.t && tq < to.t))
                {
                    const float f = (to.t - tp) / (tq - tp);
                    cut.push_back({p.x + (q.x - p.x) * f, p.y + (q.y - p.y) * f});
                }
            }
        const int first = dl()->VtxBuffer.Size;
        fill(cut, kWhite);
        for (int v = first; v < dl()->VtxBuffer.Size; ++v)
        {
            auto &vertex = dl()->VtxBuffer[v];
            const float f = (along(vertex.pos) - from.t) / (to.t - from.t);
            auto channel = [&](int shift) {
                const float x = float((from.color >> shift) & 255), y = float((to.color >> shift) & 255);
                return int(std::clamp(x + (y - x) * f, 0.f, 255.f) + .5f);
            };
            vertex.col = IM_COL32(channel(16), channel(8), channel(0), (vertex.col >> IM_COL32_A_SHIFT) & 255);
        }
    }
}
inline void bone(const Points &shape, ImVec2 a, ImVec2 b)
{
    gradient(shape, a, b, 170, {{0, 0xf1ede1}, {.4f, 0xe6e1d3}, {1, 0xbdb8aa}});
}
inline void shadow(ImVec2 a, ImVec2 b, float topRight)
{
    const float s = sc();
    for (const float e : {5.f, 3.f, 1.f, -1.f})
        fill(plate_shape({a.x - e * s, a.y + (4 - e) * s}, {b.x + e * s, b.y + (4 + e) * s}, topRight), IM_COL32(0, 0, 0, 26));
}
/* 45 degree stripes: on of every period pixels, measured across the stripe. */
inline void stripes(ImVec2 a, ImVec2 b, float on, float period, ImU32 c, bool rising)
{
    const float h = b.y - a.y, k = std::sqrt(2.f) * sc();
    dl()->PushClipRect(a, b, true);
    for (float x = a.x - h; x < b.x; x += period * k)
    {
        const float low = rising ? 0 : h, high = rising ? h : 0;
        dl()->AddQuadFilled({x + high, a.y}, {x + high + on * k, a.y}, {x + low + on * k, b.y}, {x + low, b.y}, c);
    }
    dl()->PopClipRect();
}
inline bool area(const char *id, ImVec2 a, ImVec2 b, bool enabled = true)
{
    ImGui::SetCursorScreenPos(a);
    ImGui::BeginDisabled(!enabled);
    const bool hit = ImGui::InvisibleButton(id, {std::max(1.f, b.x - a.x), std::max(1.f, b.y - a.y)});
    ImGui::EndDisabled();
    return hit;
}
struct Look
{
    ImU32 fill, hover, text;
    bool strong;
};
inline float button_width(const std::string &label, bool strong)
{
    return width(type(strong ? Face::Semi : Face::Body, 19), label) + 28 * sc();
}
inline bool button(const char *id, const std::string &label, ImVec2 p, const Look &look, bool enabled = true)
{
    const float w = button_width(label, look.strong), h = 36 * sc(), alpha = enabled ? 1.f : .4f;
    const bool hit = area(id, p, {p.x + w, p.y + h}, enabled);
    fill(p, {p.x + w, p.y + h}, ui::with_alpha(enabled && ImGui::IsItemHovered() ? look.hover : look.fill, alpha), 5 * sc());
    text(type(look.strong ? Face::Semi : Face::Body, 19), {p.x + 14 * sc(), p.y}, h, ui::with_alpha(look.text, alpha), label);
    return hit;
}
constexpr Look kPrimary{kOrange, rgb(0xff9242), rgb(0x17120c), true}, kDanger{rgb(0xb93a2c), rgb(0xcf4a3a), kWhite, true},
    kPlain{rgb(0x33373e), rgb(0x424750), kSideText, false};

inline std::string slot_number(int n)
{
    return n < 10 ? "0" + std::to_string(n) : std::to_string(n);
}
/* Name in 23 pixel lines, up to the given number; the last one ends with an ellipsis when there is more. */
inline void name_lines(const std::vector<std::string> &lines, const Type &t, ImVec2 p, float maxX, int most, ImU32 c)
{
    const float line = 23 * sc();
    for (int i = 0; i < int(lines.size()) && i < most; ++i)
    {
        std::string s = lines[i];
        if (i == most - 1)
            for (int k = i + 1; k < int(lines.size()); ++k)
                s += lines[k];
        text_within(t, {p.x, p.y + line * float(i)}, line, maxX, c, s);
    }
}

/* Caution plate: a refusal, a running game or a folder problem. Returns its height; draws it when asked to. */
inline float caution(ImVec2 p, float w, ImU32 c, const std::string &title, const std::string &body, bool draw)
{
    const float s = sc();
    const auto titleType = type(Face::Saira, 26), bodyType = type(Face::Semi, 18);
    const float room = w - (122 + 18) * s;
    const bool hatch = width(titleType, title) < room - 102 * s;
    const auto titles = wrap(titleType, title, room, true);
    const auto lines = wrap(bodyType, body, room);
    const float titleLine = (titles.size() > 1 ? 32 : 42) * s, titleH = titleLine * float(titles.size());
    const float h = std::max(128 * s, 8 * s + titleH + 12 * s + 23 * s * float(lines.size()));
    if (!draw)
        return h;
    const ImVec2 end{p.x + w, p.y + h};
    fill(plate_shape(p, end, 20 * s, 20 * s), c);
    fill(plate_shape(at(p, 4, 4), at(end, -4, -4), 12 * s, 12 * s), rgb(0x17181a));
    fill(at(p, 104, 4), {p.x + 108 * s, end.y - 4 * s}, c);
    const ImVec2 sign{p.x + 24 * s, p.y + h * .5f - 30 * s};
    dl()->AddTriangleFilled(at(sign, 30, 4), at(sign, 58, 54), at(sign, 2, 54), c);
    fill(at(sign, 27, 22), at(sign, 33, 38), rgb(0x17181a));
    fill(at(sign, 27, 42), at(sign, 33, 48), rgb(0x17181a));
    if (hatch)
        stripes({end.x - 114 * s, p.y + 4 * s}, {end.x - 30 * s, p.y + 44 * s}, 7, 14, c, false);
    for (size_t i = 0; i < titles.size(); ++i)
        text(titleType, {p.x + 122 * s, p.y + 4 * s + titleLine * float(i)}, titleLine, c, titles[i]);
    const float top = p.y + 4 * s + titleH;
    fill({p.x + 108 * s, top}, {end.x - 4 * s, end.y - 4 * s}, c);
    for (size_t i = 0; i < lines.size(); ++i)
        text(bodyType, {p.x + 122 * s, top + (6 + 23 * float(i)) * s}, 23 * s, rgb(0x17120c), lines[i]);
    return h;
}
} // namespace plate
