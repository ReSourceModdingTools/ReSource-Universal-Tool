// RUT brand kit widgets (ubrand): job cards, HUD progress rings, stage chevrons, state and caution
// plates, signage and hazard stripes. Part of the shared UI kit (declarations in rsr/ui_kit.hpp).
// Everything is ImDrawList vector geometry plus text in the kit fonts (Segoe UI, Segoe UI Semibold):
// no new fonts, no per-frame allocations. Geometry follows the approved brand kit render
// (scratchpad logo/png/brand_kit.png, gen3.py); all marks are original.
#include "engine/ui_kit.hpp"
#include <imgui_internal.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <cfloat>
#include <filesystem>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace rsr::ui
{
namespace
{
constexpr float kPi = 3.14159265358979f;
constexpr ImU32 hex(unsigned rgb, unsigned a = 255)
{
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, a);
}
ImU32 mixc(ImU32 a, ImU32 b, float t)
{
    auto ch = [&](int s) {
        const float x = float((a >> s) & 255), y = float((b >> s) & 255);
        return unsigned(x + (y - x) * t + .5f) << s;
    };
    return ch(IM_COL32_R_SHIFT) | ch(IM_COL32_G_SHIFT) | ch(IM_COL32_B_SHIFT) | ch(IM_COL32_A_SHIFT);
}
bool g_grit = true;

// ---------------------------------------------------------------- stroker
// Polyline stroker on a fixed buffer. Sharp corners get round joins (split + disc) so thick ImGui
// polylines never grow miter spikes; ends get butt, square or round caps.
enum Cap : int
{
    CapButt,
    CapSquare,
    CapRound
};
struct Stroker
{
    ImDrawList *d;
    ImU32 col;
    float th;
    Cap cap;
    /* inline storage covers normal glyph paths without heap use; longer paths spill to the heap, never drop points */
    ImVec2 small[200];
    std::vector<ImVec2> big;
    ImVec2 *p = small;
    int room = 200;
    int n = 0;
    void push(ImVec2 a)
    {
        if (n == room)
        {
            big.resize(std::size_t(room) * 2);
            if (p == small)
                std::copy(small, small + n, big.begin());
            p = big.data();
            room = int(big.size());
        }
        p[n++] = a;
    }
    Stroker(ImDrawList *dl, ImU32 c, float thickness, Cap caps) : d(dl), col(c), th(thickness), cap(caps) {}
    void move(ImVec2 a)
    {
        flush(false);
        p[0] = a;
        n = 1;
    }
    void line(ImVec2 a)
    {
        if (n > 0 && std::fabs(p[n - 1].x - a.x) < 1e-3f && std::fabs(p[n - 1].y - a.y) < 1e-3f)
            return;
        push(a);
    }
    bool sharp(ImVec2 a, ImVec2 b, ImVec2 c) const
    {
        ImVec2 u(b.x - a.x, b.y - a.y), v(c.x - b.x, c.y - b.y);
        const float lu = std::sqrt(u.x * u.x + u.y * u.y), lv = std::sqrt(v.x * v.x + v.y * v.y);
        if (lu < 1e-4f || lv < 1e-4f)
            return false;
        return (u.x * v.x + u.y * v.y) / (lu * lv) < .77f; /* turn > ~40 degrees */
    }
    void disc(ImVec2 a) { d->AddCircleFilled(a, th * .5f, col, th < 6 ? 8 : 0); }
    void run(ImVec2 *q, int m, Cap c0, Cap c1)
    {
        if (m < 2)
            return;
        const float h = th * .5f;
        const ImVec2 s0 = q[0], s1 = q[m - 1];
        auto dir = [](ImVec2 a, ImVec2 b) {
            const float dx = b.x - a.x, dy = b.y - a.y, l = std::sqrt(dx * dx + dy * dy);
            return l > 1e-5f ? ImVec2(dx / l, dy / l) : ImVec2(0, 0);
        };
        if (c0 == CapSquare)
        {
            const ImVec2 t = dir(q[1], q[0]);
            q[0] = {q[0].x + t.x * h, q[0].y + t.y * h};
        }
        if (c1 == CapSquare)
        {
            const ImVec2 t = dir(q[m - 2], q[m - 1]);
            q[m - 1] = {q[m - 1].x + t.x * h, q[m - 1].y + t.y * h};
        }
        d->AddPolyline(q, m, col, ImDrawFlags_None, th);
        q[0] = s0;
        q[m - 1] = s1;
        if (c0 == CapRound)
            disc(s0);
        if (c1 == CapRound)
            disc(s1);
    }
    void open_path(ImVec2 *q, int m, Cap c0, Cap c1)
    {
        if (m == 1)
        {
            if (cap == CapRound)
                disc(q[0]);
            else
                d->AddRectFilled({q[0].x - th * .5f, q[0].y - th * .5f}, {q[0].x + th * .5f, q[0].y + th * .5f}, col);
            return;
        }
        int start = 0;
        for (int i = 1; i < m - 1; ++i)
            if (sharp(q[i - 1], q[i], q[i + 1]))
            {
                run(q + start, i - start + 1, start == 0 ? c0 : CapButt, CapButt);
                disc(q[i]);
                start = i;
            }
        run(q + start, m - start, start == 0 ? c0 : CapButt, c1);
    }
    void flush(bool closed)
    {
        if (n == 0)
            return;
        if (closed && n > 2 && std::fabs(p[n - 1].x - p[0].x) < 1e-3f && std::fabs(p[n - 1].y - p[0].y) < 1e-3f)
            --n;
        if (!closed || n < 3)
        {
            open_path(p, n, cap, cap);
            n = 0;
            return;
        }
        int k = -1;
        for (int i = 0; i < n && k < 0; ++i)
            if (sharp(p[(i + n - 1) % n], p[i], p[(i + 1) % n]))
                k = i;
        if (k < 0)
        {
            d->AddPolyline(p, n, col, ImDrawFlags_Closed, th);
            n = 0;
            return;
        }
        ImVec2 qs[201];
        std::vector<ImVec2> qh;
        ImVec2 *q = qs;
        if (n + 1 > 201)
        {
            qh.resize(std::size_t(n) + 1);
            q = qh.data();
        }
        for (int i = 0; i <= n; ++i)
            q[i] = p[(k + i) % n];
        open_path(q, n + 1, CapRound, CapRound);
        n = 0;
    }
    void close() { flush(true); }
    ~Stroker() { flush(false); }
};
int arc_segments(float radius_px, float sweep)
{
    const float full = std::max(radius_px * 1.2f, 24.f);
    return std::max(int(std::ceil(full * std::fabs(sweep) / (2 * kPi))), 2); /* segments follow the pixel radius */
}
void stroker_arc(Stroker &s, ImVec2 c, ImVec2 r, float a0, float a1)
{
    const int seg = arc_segments(std::max(r.x, r.y), a1 - a0);
    for (int i = 0; i <= seg; ++i)
    {
        const float a = a0 + (a1 - a0) * float(i) / float(seg);
        s.line({c.x + r.x * std::cos(a), c.y + r.y * std::sin(a)});
    }
}

// ---------------------------------------------------------------- deliberate wear (grit)
// Sparse, designed print wear for large display elements only: a few paint chips that bite into
// edges and two or three ink scuffs. Seeded per element, identical every frame. Never on small
// text or icons (callers gate on size and brand_grit()).
struct Rng
{
    unsigned s;
    float next()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return float(s & 0xffffff) / float(0xffffff);
    }
};
void chip_poly(ImDrawList *d, ImVec2 c, float r, ImU32 col, Rng &g)
{
    ImVec2 q[6];
    const int n = 4 + int(g.next() * 2.f);
    const float a0 = g.next() * kPi;
    for (int i = 0; i < n; ++i)
    {
        const float a = a0 + 2 * kPi * float(i) / float(n) + (g.next() - .5f) * .5f, rr = r * (.55f + .45f * g.next());
        q[i] = {c.x + std::cos(a) * rr * 1.4f, c.y + std::sin(a) * rr};
    }
    d->AddConcavePolyFilled(q, n, col);
}
void wear(ImDrawList *d, const ImRect &r, ImU32 chip, ImU32 scuff, unsigned seed, int chips, int scuffs, bool edges)
{
    Rng g{seed | 1u};
    const float h = r.GetHeight(), w = r.GetWidth();
    d->PushClipRect(r.Min, r.Max, true);
    for (int i = 0; i < chips; ++i)
    {
        ImVec2 c;
        const float side = g.next(), t = g.next();
        if (edges)
        {
            c = side < .35f   ? ImVec2(r.Min.x + t * w, r.Min.y)
                : side < .7f  ? ImVec2(r.Min.x + t * w, r.Max.y)
                : side < .85f ? ImVec2(r.Min.x, r.Min.y + t * h)
                              : ImVec2(r.Max.x, r.Min.y + t * h);
        }
        else
            c = {r.Min.x + t * w, r.Min.y + g.next() * h};
        chip_poly(d, c, h * (.012f + .022f * g.next()), chip, g);
    }
    for (int i = 0; i < scuffs; ++i)
    {
        const ImVec2 a(r.Min.x + g.next() * w, r.Min.y + (.15f + .7f * g.next()) * h);
        const float len = w * (.08f + .14f * g.next()), ang = (g.next() - .5f) * .35f;
        d->AddLine(a, {a.x + std::cos(ang) * len, a.y + std::sin(ang) * len}, with_alpha(scuff, .55f),
                   std::max(1.f, h * .006f));
    }
    d->PopClipRect();
}

/* One weathering pass over a finished element, surface and lettering together, like paint on a worn
   plate: fine pinhole speckle (the splash grain), a few chips biting into edges, faint scratches.
   Deterministic per element; strength fades out for elements under about 28 px tall. */
void weather(ImDrawList *d, const ImRect &r, ImU32 hole, ImU32 dust, unsigned seed, float amount)
{
    const float s = met().scale > 0 ? met().scale : 1.f;
    const float h = r.GetHeight(), w = r.GetWidth();
    const float k = amount * std::clamp((h - 24.f * s) / (56.f * s), 0.f, 1.f);
    if (k <= 0 || w <= 0)
        return;
    Rng g{seed * 2654435761u | 1u};
    d->PushClipRect(r.Min, r.Max, true);
    const float cell = std::max(1.f, std::round(h / 140.f));
    const int specks = std::min(650, int(w * h / (cell * cell) * .007f * k));
    const ImRect in(r.Min.x + h * .08f, r.Min.y + h * .08f, r.Max.x - h * .08f, r.Max.y - h * .08f);
    for (int i = 0; i < specks; ++i)
    {
        const float x = std::floor(r.Min.x + g.next() * w), y = std::floor(r.Min.y + g.next() * h);
        const float z = g.next() < .18f ? cell * 2 : cell;
        const bool light = g.next() < .22f;
        if (light && !in.Contains(ImVec2(x, y)))
            continue;
        d->AddRectFilled({x, y}, {x + z, y + z},
                         light ? with_alpha(dust, .18f + .2f * g.next()) : with_alpha(hole, .45f + .45f * g.next()));
    }
    const int chips = int(3 + 9 * k);
    for (int i = 0; i < chips; ++i)
    {
        const float side = g.next(), t = g.next();
        const ImVec2 c = side < .3f   ? ImVec2(r.Min.x + t * w, r.Min.y)
                         : side < .6f ? ImVec2(r.Min.x + t * w, r.Max.y)
                         : side < .8f ? ImVec2(r.Min.x, r.Min.y + t * h)
                                      : ImVec2(r.Max.x, r.Min.y + t * h);
        chip_poly(d, c, h * (.008f + .018f * g.next()), hole, g);
    }
    const int scratches = int(2 + 4 * k);
    for (int i = 0; i < scratches; ++i)
    {
        const ImVec2 a(in.Min.x + g.next() * in.GetWidth(), in.Min.y + g.next() * in.GetHeight());
        const float len = w * (.04f + .12f * g.next()), ang = (g.next() - .5f) * .5f;
        d->AddLine(a, {a.x + std::cos(ang) * len, a.y + std::sin(ang) * len}, with_alpha(dust, .22f), 1.f);
    }
    d->PopClipRect();
}

// ---------------------------------------------------------------- item helper
bool brand_item(const char *id, ImVec2 size, ImRect *bb, bool *hovered, bool *pressed, bool clickable)
{
    *hovered = *pressed = false;
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return false;
    const ImVec2 p = window->DC.CursorPos;
    *bb = ImRect(p, {p.x + size.x, p.y + size.y});
    ImGui::ItemSize(*bb);
    const ImGuiID gid = window->GetID(id);
    if (!ImGui::ItemAdd(*bb, gid))
        return false;
    if (clickable)
    {
        bool held = false;
        *pressed = ImGui::ButtonBehavior(*bb, gid, hovered, &held);
    }
    else
        *hovered = ImGui::IsItemHovered();
    return true;
}
void chamfer_path(ImVec2 *q, ImRect r, float tl, float br)
{
    q[0] = {r.Min.x + tl, r.Min.y};
    q[1] = {r.Max.x, r.Min.y};
    q[2] = {r.Max.x, r.Max.y - br};
    q[3] = {r.Max.x - br, r.Max.y};
    q[4] = {r.Min.x, r.Max.y};
    q[5] = {r.Min.x, r.Min.y + tl};
}
void chamfer_fill(ImDrawList *d, ImRect r, float tl, float br, ImU32 c)
{
    ImVec2 q[6];
    chamfer_path(q, r, tl, br);
    d->AddConvexPolyFilled(q, 6, c);
}
void chamfer_frame(ImDrawList *d, ImRect r, float tl, float br, ImU32 c, float th)
{
    const float h = th * .5f;
    ImRect in(r.Min.x + h, r.Min.y + h, r.Max.x - h, r.Max.y - h);
    ImVec2 q[6];
    chamfer_path(q, in, tl - h * .4f, br - h * .4f);
    d->AddPolyline(q, 6, c, ImDrawFlags_Closed, th);
}
float sc()
{
    return met().scale > 0 ? met().scale : 1.f;
}
}

// ---------------------------------------------------------------- brand tokens and text
const BrandTokens &brand_tok()
{
    static BrandTokens b{
        hex(0xFF7A1A),
        hex(0xC2410C),
        hex(0x15161A),
        hex(0xE8E0CC),
        hex(0xF3F4F6),
        hex(0x3DDC84),
        hex(0xE5484D),
        {hex(0x4C8DFF), hex(0xFF7A1A), hex(0xFFC23A), hex(0xE5484D)},
        {hex(0x6B7079), hex(0x4A5D73), hex(0x2F8A8A), hex(0x6E7A3A), hex(0xE5B53A), hex(0xFF7A1A), hex(0xD63F2F)}};
    return b;
}
ImU32 brand_stage_color(int stage)
{
    const auto &s = brand_tok().stage;
    return s[std::clamp(stage, 0, int(std::size(s)) - 1)];
}
ImU32 brand_rank_color(int rank)
{
    const auto &r = brand_tok().rank;
    return r[std::clamp(rank, 0, int(std::size(r)) - 1)];
}
void set_brand_grit(bool on)
{
    g_grit = on;
}
bool brand_grit()
{
    return g_grit;
}

// Text uses the kit's own UI fonts (Segoe UI body, Segoe UI Semibold for titles), as given: no
// forced caps, no letter spacing, no synthetic weight. Positions are cap-top based and pixel aligned.
namespace
{
/* Brand fonts (user picked, OFL, shipped in fonts/ next to the exe): Saira SemiBold for brand titles and
   digits, Saira Medium for brand section heads, Saira Stencil One for sign lettering. Missing files fall
   back to the kit fonts. Loaded once per ImGui context by kit_begin_frame (atlas unlocked). */
struct BrandFonts
{
    ImGuiContext *ctx = nullptr;
    ImFont *stencil = nullptr;
    ImFont *semi = nullptr;
    ImFont *medium = nullptr;
    ImFont *sign_override = nullptr;
};
BrandFonts &bf()
{
    static BrandFonts b;
    return b;
}
/* style 0 kit body, 1 kit semibold, 2 sign (Saira Stencil One), 3 brand title (Saira SemiBold),
   4 brand label (Saira Medium) */
ImFont *kit_font(int style)
{
    const auto &b = bf();
    const bool here = b.ctx == ImGui::GetCurrentContext();
    if (here)
    {
        if (style == 2)
        {
            if (b.sign_override)
                return b.sign_override;
            if (b.stencil)
                return b.stencil;
            style = 3;
        }
        if (style == 3 && b.semi)
            return b.semi;
        if (style == 4 && (b.medium || b.semi))
            return b.medium ? b.medium : b.semi;
    }
    if (style)
        push_font_semibold();
    else
        push_font_small();
    ImFont *f = ImGui::GetFont();
    pop_font();
    return f;
}
struct CapMetrics
{
    ImFont *f = nullptr;
    float cap = .7f, top = .3f;
};
const CapMetrics &cap_metrics(ImFont *f)
{
    static CapMetrics m[8];
    for (auto &e : m)
        if (e.f == f)
            return e;
    static int next = 0;
    CapMetrics &e = m[next];
    next = (next + 1) & 7;
    e = CapMetrics{};
    e.f = f;
    if (ImFontBaked *b = f->GetFontBaked(100.f))
        if (const ImFontGlyph *g = b->FindGlyphNoFallback('H'))
        {
            e.cap = (g->Y1 - g->Y0) / 100.f;
            e.top = g->Y0 / 100.f;
        }
    return e;
}
float txt_size(ImFont *f, float cap_h)
{
    return std::max(8.f, std::round(cap_h / cap_metrics(f).cap));
}
float txt(ImDrawList *d, ImVec2 pos, float cap_h, ImU32 col, const char *text, int strong)
{
    if (!text || !*text)
        return 0;
    ImFont *f = kit_font(strong);
    const float size = txt_size(f, cap_h);
    d->AddText(f, size, {std::round(pos.x), std::round(pos.y - cap_metrics(f).top * size)}, col, text);
    return f->CalcTextSizeA(size, FLT_MAX, 0, text).x;
}
float txt_w(const char *text, float cap_h, int strong)
{
    if (!text || !*text)
        return 0;
    ImFont *f = kit_font(strong);
    return f->CalcTextSizeA(txt_size(f, cap_h), FLT_MAX, 0, text).x;
}
/* tight ink box of a glyph from its atlas coverage (alpha >= 25 percent), in pixels relative to the pen */
bool glyph_ink(const ImFontGlyph *g, ImRect *out)
{
    ImTextureData *tex = ImGui::GetIO().Fonts->TexData;
    if (!g || !g->Visible || !tex || !tex->Pixels)
        return false;
    const int W = tex->Width, H = tex->Height;
    const int x0 = int(std::lround(g->U0 * W)), x1 = int(std::lround(g->U1 * W)), y0 = int(std::lround(g->V0 * H)),
              y1 = int(std::lround(g->V1 * H));
    if (x1 <= x0 || y1 <= y0)
        return false;
    int l = x1, r = x0 - 1, t = y1, bt = y0 - 1;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
        {
            const unsigned char *px = tex->Pixels + (size_t(y) * W + x) * tex->BytesPerPixel;
            const int a = tex->Format == ImTextureFormat_Alpha8 ? px[0] : px[3];
            if (a >= 64)
            {
                l = std::min(l, x);
                r = std::max(r, x);
                t = std::min(t, y);
                bt = std::max(bt, y);
            }
        }
    if (r < l)
        return false;
    const float sx = (g->X1 - g->X0) / float(x1 - x0), sy = (g->Y1 - g->Y0) / float(y1 - y0);
    *out = ImRect(g->X0 + float(l - x0) * sx, g->Y0 + float(t - y0) * sy, g->X0 + float(r + 1 - x0) * sx,
                  g->Y0 + float(bt + 1 - y0) * sy);
    return true;
}
/* bounding box of the vertices added since v0 (the drawn ink, for optical centring) */
ImRect vtx_bounds(ImDrawList *d, int v0)
{
    ImRect r(FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = v0; i < d->VtxBuffer.Size; ++i)
        r.Add(d->VtxBuffer[i].pos);
    return r;
}
void vtx_shift(ImDrawList *d, int v0, ImVec2 o)
{
    for (int i = v0; i < d->VtxBuffer.Size; ++i)
    {
        d->VtxBuffer[i].pos.x += o.x;
        d->VtxBuffer[i].pos.y += o.y;
    }
}
}
void set_role_font(FontRole role, ImFont *font)
{
    if (role == FontRole::Sign && bf().ctx == ImGui::GetCurrentContext())
        bf().sign_override = font;
}
ImFont *role_font(FontRole role)
{
    return kit_font(role == FontRole::Sign ? 2 : role == FontRole::Brand ? 3 : 0);
}
void font_roles_ensure()
{
    auto *ctx = ImGui::GetCurrentContext();
    if (!ctx)
        return;
    auto &b = bf();
    if (b.ctx == ctx)
        return;
    auto &io = ImGui::GetIO();
    if (!io.Fonts || io.Fonts->Locked)
        return;
    b = BrandFonts{};
    b.ctx = ctx;
    wchar_t exe[MAX_PATH]{};
    const DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return;
    const std::filesystem::path dir = std::filesystem::path(exe).parent_path() / L"fonts";
    auto load = [&](const wchar_t *rel) -> ImFont * {
        std::error_code ec;
        const auto p = dir / rel;
        if (!std::filesystem::exists(p, ec))
            return nullptr;
        const auto u8 = p.u8string();
        ImFontConfig cfg;
        cfg.PixelSnapH = true;
        return io.Fonts->AddFontFromFileTTF(reinterpret_cast<const char *>(u8.c_str()), 19.f, &cfg);
    };
    b.stencil = load(L"SairaStencilOne/SairaStencilOne-Regular.ttf");
    b.semi = load(L"Saira/Saira-SemiBold.ttf");
    b.medium = load(L"Saira/Saira-Medium.ttf");
}

// ---------------------------------------------------------------- Re mark
void draw_re_mark(ImDrawList *d, ImVec2 c, float size, ImU32 r_col, ImU32 e_col)
{
    /* "Re" set in the Sign font (Saira Stencil One), centred on the real ink of both glyphs */
    ImFont *f = kit_font(2);
    const float fs = txt_size(f, size * .5f);
    ImFontBaked *b = f->GetFontBaked(fs);
    if (!b)
        return;
    const ImFontGlyph *gr = b->FindGlyph('R');
    const ImFontGlyph *ge = b->FindGlyph('e');
    if (!gr || !ge)
        return;
    ImRect ir, ie;
    if (!glyph_ink(gr, &ir))
        ir = ImRect(gr->X0, gr->Y0, gr->X1, gr->Y1);
    if (!glyph_ink(ge, &ie))
        ie = ImRect(ge->X0, ge->Y0, ge->X1, ge->Y1);
    const float adv = std::round(b->GetCharAdvance('R'));
    ie.Translate({adv, 0});
    ImRect un = ir;
    un.Add(ie);
    const ImVec2 pen(std::round(c.x - un.GetCenter().x), std::round(c.y - un.GetCenter().y));
    f->RenderChar(d, fs, pen, r_col, 'R');
    f->RenderChar(d, fs, {pen.x + adv, pen.y}, e_col, 'e');
}

// ---------------------------------------------------------------- hazard stripe
void draw_hazard_stripe(ImDrawList *d, ImVec2 a, ImVec2 b, ImU32 stripe, ImU32 base, float period)
{
    const auto &bt = brand_tok();
    if (!stripe)
        stripe = bt.orange;
    if (!base)
        base = bt.ink;
    const float h = b.y - a.y;
    if (h <= 0 || b.x <= a.x)
        return;
    if (period <= 0)
        period = h * 1.52f;
    period = std::max(6.f, period);
    const float w = period * .5f, slant = std::min(h, period * .66f);
    d->AddRectFilled(a, b, base);
    d->PushClipRect(a, b, true);
    for (float x = a.x - slant - period; x < b.x; x += period)
        d->AddQuadFilled({x, b.y}, {x + w, b.y}, {x + w + slant, a.y}, {x + slant, a.y}, stripe);
    d->PopClipRect();
}
void hazard_stripe(float width, float height)
{
    auto *window = ImGui::GetCurrentWindow();
    if (window->SkipItems)
        return;
    if (width <= 0)
        width = ImGui::GetContentRegionAvail().x;
    if (height <= 0)
        height = 6 * sc();
    const ImVec2 p = window->DC.CursorPos;
    const ImRect bb(p, {p.x + width, p.y + height});
    ImGui::ItemSize(bb);
    if (!ImGui::ItemAdd(bb, 0))
        return;
    draw_hazard_stripe(window->DrawList, bb.Min, bb.Max);
}

// ---------------------------------------------------------------- HUD progress ring
void draw_progress_ring(ImDrawList *d, ImVec2 c, float diameter, float fraction, int stage, Icon centre, bool mark)
{
    const auto &t = tok();
    stage = std::clamp(stage, 0, int(std::size(brand_tok().stage)) - 1);
    const ImU32 col = brand_stage_color(stage);
    const float u = diameter / 132.f;
    const bool tiny = diameter < 56 * sc();
    const int segs = tiny ? 12 : 24;
    const float step = 2 * kPi / float(segs), gap = tiny ? .30f : .26f;
    const float rr = 40 * u, sw = (tiny ? 9.f : 7.f) * u;
    d->AddCircleFilled(c, 30 * u, with_alpha(col, .12f), 0);
    const bool spin = fraction < 0;
    const int lit = spin ? 0 : int(std::lround(std::clamp(fraction, 0.f, 1.f) * float(segs)));
    const int head = spin ? int(std::fmod(ImGui::GetTime() * double(segs) * .75, double(segs))) : 0;
    const ImU32 off = t.hover;
    for (int i = 0; i < segs; ++i)
    {
        const float a0 = -kPi * .5f + float(i) * step + step * gap * .5f, a1 = a0 + step * (1 - gap);
        ImU32 sc_ = off;
        if (spin)
        {
            const int age = (head - i + segs) % segs;
            if (age < segs / 3)
                sc_ = mixc(off, col, 1.f - float(age) / float(segs / 3));
        }
        else if (i < lit)
            sc_ = col;
        d->PathArcTo(c, rr, a0, a1, tiny ? 2 : 4);
        d->PathStroke(sc_, ImDrawFlags_None, sw);
    }
    if (!tiny)
    {
        const int ray_step = (stage == 0 ? 90 : stage == 1 ? 45 : stage == 2 ? 30 : 15);
        const float r0 = 48 * u, r1 = (56 + 1.5f * float(stage)) * u, rw = std::max(1.f, 2.4f * u);
        for (int deg = -90; deg < 270; deg += ray_step)
        {
            const float a = float(deg) * kPi / 180.f;
            const ImVec2 v(std::cos(a), std::sin(a));
            const ImVec2 p0(c.x + v.x * r0, c.y + v.y * r0), p1(c.x + v.x * r1, c.y + v.y * r1);
            d->AddLine(p0, p1, col, rw);
            d->AddCircleFilled(p0, rw * .5f, col, 6);
            d->AddCircleFilled(p1, rw * .5f, col, 6);
        }
    }
    if (centre != Icon::None)
        draw_icon(d, centre, c, tiny ? diameter * .4f : 26 * u, t.text);
    else if (mark && !tiny)
        draw_re_mark(d, {c.x, c.y + u}, 64 * .52f * u, brand_tok().white, col);
}
void progress_ring(const char *id, float fraction, int stage, float diameter, Icon centre)
{
    if (diameter <= 0)
        diameter = 96 * sc();
    ImRect bb;
    bool hv, hd;
    if (!brand_item(id, {diameter, diameter}, &bb, &hv, &hd, false))
        return;
    draw_progress_ring(ImGui::GetWindowDrawList(), bb.GetCenter(), diameter, fraction, stage, centre, true);
}

// ---------------------------------------------------------------- stage chevrons
void draw_stage_chevron(ImDrawList *d, ImVec2 pos, float height, int rank)
{
    rank = std::clamp(rank, 0, int(std::size(brand_tok().rank)) - 1);
    const float u = height / 96.f;
    auto P = [&](float x, float y) {
        return ImVec2(pos.x + x * u, pos.y + y * u);
    };
    const ImVec2 q[6] = {P(4, 8), P(42, 30), P(80, 8), P(80, 62), P(42, 88), P(4, 62)};
    d->AddConcavePolyFilled(q, 6, brand_rank_color(rank));
    const ImVec2 top[3] = {P(4, 8), P(42, 30), P(80, 8)};
    d->AddPolyline(top, 3, with_alpha(IM_COL32_WHITE, .35f), ImDrawFlags_None, std::max(1.f, 2 * u));
    /* digit centred on its real ink (atlas coverage), not its advance or line box: on the chevron axis and
    midway between the bottom of the top notch (y 30) and the start of the bottom point (y 62) */
    ImFont *f = kit_font(3);
    const float size = txt_size(f, std::max(22 * u, 7.f));
    ImFontBaked *b = f->GetFontBaked(size);
    const ImWchar ch = ImWchar('0' + rank);
    const ImFontGlyph *g = b ? b->FindGlyph(ch) : nullptr;
    if (!g)
        return;
    ImRect ink;
    const bool real_ink = glyph_ink(g, &ink);
    if (!real_ink)
        ink = ImRect(g->X0, g->Y0, g->X1, g->Y1);
    const ImVec2 target(pos.x + 42 * u, pos.y + 46 * u);
    f->RenderChar(d, size, {std::round(target.x - ink.GetCenter().x), std::round(target.y - ink.GetCenter().y)},
                  IM_COL32_WHITE, ch);
}
void stage_chevron(int rank, float height, const char *tooltip)
{
    if (height <= 0)
        height = 40 * sc();
    char id[16];
    std::snprintf(id, sizeof id, "##chev%d", rank);
    ImRect bb;
    bool hv, hd;
    if (!brand_item(id, {height * 84.f / 96.f, height}, &bb, &hv, &hd, false))
        return;
    draw_stage_chevron(ImGui::GetWindowDrawList(), bb.Min, height, rank);
    if (tooltip && hv)
        ImGui::SetTooltip("%s", tooltip);
}

// ---------------------------------------------------------------- state and caution plates
// Built like painted industrial signage: a header bar that carries the word at bar size, a square
// symbol tile on the plate grid, one subhead line, small reference print, rivets and a tick ruler.
// One weathering pass covers the finished plate and its lettering together.
namespace
{
void rivet(ImDrawList *d, ImVec2 c, float r, ImU32 col)
{
    d->AddCircleFilled(c, r, col, 10);
    d->AddCircleFilled({c.x - r * .3f, c.y - r * .3f}, r * .35f, with_alpha(IM_COL32_WHITE, .25f), 6);
}
void tick_ruler(ImDrawList *d, float x0, float x1, float y, float step, float minor, float major, ImU32 col)
{
    const float w = std::max(1.f, std::round(step * .18f));
    int i = 0;
    for (float x = std::round(x0); x <= x1 - w; x += step, ++i)
    {
        const float h = i % 5 == 0 ? major : minor;
        d->AddRectFilled({std::round(x), std::round(y - h)}, {std::round(x) + w, std::round(y)}, col);
    }
}
/* Painted surface: low-frequency mottle of soft light and dark blots, drawn after the lettering so
   paint and letters share it. Fixed blot count per element, deterministic. */
void paint_mottle(ImDrawList *d, const ImRect &r, ImU32 lite, ImU32 dark, unsigned seed, float amount)
{
    const float h = r.GetHeight(), w = r.GetWidth();
    if (amount <= 0 || h <= 0 || w <= 0)
        return;
    Rng g{seed * 2246822519u | 1u};
    d->PushClipRect(r.Min, r.Max, true);
    const int n = std::min(48, int(10 + w / h * 8));
    /* irregular blots, two nested layers each so edges fall off softly instead of reading as discs */
    for (int i = 0; i < n; ++i)
    {
        const ImVec2 c(r.Min.x + g.next() * w, r.Min.y + g.next() * h);
        const float rad = h * (.06f + .22f * g.next() * g.next()), sq = .55f + .45f * g.next(),
                    rot = g.next() * 6.2832f;
        const ImU32 col = with_alpha(g.next() < .45f ? lite : dark, amount * (.025f + .035f * g.next()));
        ImVec2 q[7];
        float jit[7];
        for (float &j : jit)
            j = .72f + .28f * g.next();
        for (float layer : {1.f, .62f})
        {
            for (int k = 0; k < 7; ++k)
            {
                const float a = rot + float(k) * 6.2832f / 7.f, rr = rad * layer * jit[k];
                q[k] = {c.x + std::cos(a) * rr, c.y + std::sin(a) * rr * sq};
            }
            d->AddConvexPolyFilled(q, 7, col);
        }
    }
    d->PopClipRect();
}
/* Diagonal hatch filling the corner triangle at c; sx/sy point into the surface. */
void hatch_corner(ImDrawList *d, ImVec2 c, float size, float pitch, ImU32 col, float sx, float sy)
{
    const float th = std::max(1.f, std::round(pitch * .5f));
    for (float k = pitch * .5f; k + th <= size; k += pitch)
    {
        const ImVec2 q[4] = {
            {c.x + sx * k, c.y}, {c.x + sx * (k + th), c.y}, {c.x, c.y + sy * (k + th)}, {c.x, c.y + sy * k}};
        d->AddConvexPolyFilled(q, 4, col);
    }
}
/* Base bar along the plate foot with a gap holding upright ticks. */
void base_bar(ImDrawList *d, float x0, float x1, float y1, float h, ImU32 col, float gap_x, float gap_w, int ticks,
              float tick_h)
{
    x0 = std::round(x0);
    x1 = std::round(x1);
    y1 = std::round(y1);
    h = std::max(1.f, std::round(h));
    gap_x = std::round(gap_x);
    gap_w = std::round(gap_w);
    d->AddRectFilled({x0, y1 - h}, {gap_x, y1}, col);
    d->AddRectFilled({gap_x + gap_w, y1 - h}, {x1, y1}, col);
    const float tw = std::max(1.f, std::round(h * .7f)), step = gap_w / float(ticks + 1);
    for (int i = 1; i <= ticks; ++i)
    {
        const float x = std::round(gap_x + step * float(i) - tw * .5f);
        d->AddRectFilled({x, std::round(y1 - tick_h)}, {x + tw, y1}, col);
    }
}
}
bool state_plate(const char *id, PlateKind kind, const char *title, const char *subtitle, ImVec2 size, const char *code)
{
    const auto &bt = brand_tok();
    const auto &t = tok();
    const float s = sc();
    const bool caution = kind == PlateKind::Caution || kind == PlateKind::Danger;
    const float H = std::round(size.y > 0 ? size.y : (caution ? 84 : 60) * s);
    const float u = H / 100.f;
    const float m = std::max(3.f, std::round(6 * u));
    const float code_cap = std::max(6.5f * s, 7 * u), sub_cap = std::max(8.5f * s, (caution ? 12 : 11) * u);
    const float tile = H - 2 * m, bar_h = std::round(H * (caution ? .46f : .42f)) - m,
                title_cap = std::max(7.f, std::round(bar_h * .56f));
    const float tx_pad = std::max(5.f, 10 * u), rail = kind == PlateKind::Danger ? std::round(14 * u) : 0.f;
    const float tw = txt_w(title, title_cap, 3), sw = subtitle ? txt_w(subtitle, sub_cap, 4) : 0.f,
                cw = code ? txt_w(code, code_cap, 4) : 0.f;
    const float inner = std::max(tw + bar_h, sw + (code ? cw + 12 * u : 0.f));
    const float W = std::round(size.x > 0   ? size.x
                               : size.x < 0 ? ImGui::GetContentRegionAvail().x + size.x
                                            : m + tile + m + tx_pad + inner + tx_pad + m + (rail > 0 ? rail + m : 0.f));
    ImRect bb;
    bool hv = false, pressed = false;
    if (!brand_item(id, {W, H}, &bb, &hv, &pressed, true))
        return false;
    auto *d = ImGui::GetWindowDrawList();
    if (!ImGui::IsRectVisible(bb.Min, bb.Max))
        return pressed;
    const float ch = std::round(8 * u);
    const ImRect cell(bb.Min.x + m, bb.Min.y + m, bb.Min.x + m + tile, bb.Max.y - m);
    const float x0 = cell.Max.x + m, x1 = bb.Max.x - m - (rail > 0 ? rail + m : 0.f);
    const ImRect bar(x0, bb.Min.y + m, x1, bb.Min.y + m + bar_h);
    const float body_top = bar.Max.y, body_bot = bb.Max.y - m - std::max(3.f, 5 * u);
    const float sub_y = std::round(body_top + (body_bot - body_top - sub_cap) * .5f);
    if (caution)
    {
        const ImU32 fill = hv ? mixc(bt.orange, bt.white, .08f) : bt.orange, ink = bt.ink;
        chamfer_fill(d, bb, ch, ch, fill);
        /* hazard tile: ink square, triangle in plate colour, exclamation in ink */
        d->AddRectFilled(cell.Min, cell.Max, ink);
        {
            const ImVec2 c = cell.GetCenter();
            const float r = tile * .36f;
            const ImVec2 a(c.x, c.y - r * 1.0f), b(c.x + r * 1.1f, c.y + r * .85f), e(c.x - r * 1.1f, c.y + r * .85f);
            d->AddTriangleFilled(a, b, e, fill);
            const float sw2 = std::max(1.5f, r * .16f);
            d->AddRectFilled({std::round(c.x - sw2 * .5f), c.y - r * .35f},
                             {std::round(c.x - sw2 * .5f) + sw2, c.y + r * .3f}, ink);
            d->AddRectFilled({std::round(c.x - sw2 * .5f), c.y + r * .45f},
                             {std::round(c.x - sw2 * .5f) + sw2, c.y + r * .45f + sw2}, ink);
        }
        /* header bar with the word sized to it */
        d->AddRectFilled(bar.Min, bar.Max, ink);
        txt(d, {bar.Min.x + tx_pad, std::round(bar.Min.y + (bar.GetHeight() - title_cap) * .5f)}, title_cap, fill,
            title, 3);
        if (subtitle)
            txt(d, {bar.Min.x + tx_pad, sub_y}, sub_cap, ink, subtitle, 4);
        if (code)
            txt(d, {bar.Max.x - tx_pad * .5f - cw, sub_y + sub_cap - code_cap}, code_cap, with_alpha(ink, .8f), code,
                4);
        hatch_corner(d, {bar.Max.x, bar.Min.y}, std::round(bar_h * .95f), std::max(3.f, std::round(bar_h * .24f)), fill,
                     -1, 1);
        base_bar(d, bar.Min.x, bar.Max.x, bb.Max.y - m, std::max(2.f, 3 * u), ink, bar.Max.x - std::round(44 * u),
                 std::round(16 * u), 2, std::max(4.f, 9 * u));
        if (rail > 0)
            draw_hazard_stripe(d, {x1 + m, bb.Min.y + m}, {bb.Max.x - m, bb.Max.y - m}, ink, fill, rail * 1.4f);
        const float rr = std::max(1.2f, 1.8f * u);
        rivet(d, {bb.Max.x - m * .5f, bb.Min.y + m * .5f}, rr, ink);
        rivet(d, {bb.Min.x + m * .5f, bb.Max.y - m * .5f}, rr, ink);
        if (g_grit)
        {
            paint_mottle(d, bb, bt.rank[4], bt.ink, ImHashStr(title ? title : "plate"), .9f);
            weather(d, bb, t.bg, bt.bone, ImHashStr(title ? title : "plate"), 1.f);
        }
    }
    else
    {
        const bool ok = kind == PlateKind::Access;
        const ImU32 col = ok ? bt.go : bt.stop;
        chamfer_fill(d, bb, ch, ch, with_alpha(col, hv ? .16f : .10f));
        chamfer_frame(d, bb, ch, ch, col, std::max(1.f, std::round(1.6f * u)));
        /* state graphic fills its square cell */
        d->AddRectFilled(cell.Min, cell.Max, with_alpha(col, .16f));
        {
            const ImVec2 c = cell.GetCenter();
            const float r = tile * .34f, th = std::max(2.f, tile * .11f);
            if (ok)
            {
                for (int i = 0; i < 3; ++i)
                {
                    const float x = c.x - r * .9f + float(i) * r * .62f;
                    Stroker st(d, with_alpha(col, .45f + .275f * float(i)), th, CapButt);
                    st.move({x, c.y - r});
                    st.line({x + r * .55f, c.y});
                    st.line({x, c.y + r});
                }
            }
            else
            {
                Stroker st(d, col, th * 1.15f, CapButt);
                st.move({c.x - r, c.y - r});
                st.line({c.x + r, c.y + r});
                st.move({c.x + r, c.y - r});
                st.line({c.x - r, c.y + r});
            }
        }
        /* state strip: solid colour, word reversed out in ink */
        d->AddRectFilled(bar.Min, bar.Max, col);
        txt(d, {bar.Min.x + tx_pad, std::round(bar.Min.y + (bar.GetHeight() - title_cap) * .5f)}, title_cap, bt.ink,
            title, 3);
        if (subtitle)
            txt(d, {bar.Min.x + tx_pad, sub_y}, sub_cap, col, subtitle, 4);
        if (code)
            txt(d, {bar.Max.x - tx_pad * .5f - cw, sub_y + sub_cap - code_cap}, code_cap, with_alpha(col, .7f), code,
                4);
        hatch_corner(d, {bar.Max.x, bar.Min.y}, std::round(bar_h * .95f), std::max(3.f, std::round(bar_h * .24f)),
                     with_alpha(bt.ink, .85f), -1, 1);
        base_bar(d, bar.Min.x, bar.Max.x, bb.Max.y - m, std::max(1.f, 2.5f * u), with_alpha(col, .7f),
                 bar.Max.x - std::round(44 * u), std::round(16 * u), 2, std::max(3.f, 8 * u));
        if (g_grit)
        {
            paint_mottle(d, bb, bt.white, bt.ink, ImHashStr(title ? title : "state"), .6f);
            weather(d, bb, t.bg, bt.bone, ImHashStr(title ? title : "state"), .6f);
        }
    }
    return pressed;
}

// ---------------------------------------------------------------- job cards
void draw_job_glyph(ImDrawList *d, ImVec2 c, float size, JobState state, float progress, ImU32 col)
{
    const float u = size / 40.f;
    switch (state)
    {
    case JobState::Done: {
        Stroker st(d, col, 6 * u, CapRound);
        st.move({c.x - 14 * u, c.y + 1 * u});
        st.line({c.x - 4 * u, c.y + 11 * u});
        st.line({c.x + 14 * u, c.y - 11 * u});
        break;
    }
    case JobState::Failed: {
        Stroker st(d, col, 6 * u, CapRound);
        st.move({c.x - 11 * u, c.y - 11 * u});
        st.line({c.x + 11 * u, c.y + 11 * u});
        st.move({c.x + 11 * u, c.y - 11 * u});
        st.line({c.x - 11 * u, c.y + 11 * u});
        break;
    }
    case JobState::Running: {
        const float r = 13 * u, w = 5 * u;
        d->AddCircle(c, r, with_alpha(col, .3f), 0, w);
        float a0, a1;
        if (progress >= 0)
        {
            a0 = -kPi * .5f;
            a1 = a0 + 2 * kPi * std::clamp(progress, 0.f, 1.f);
        }
        else
        {
            a0 = float(std::fmod(ImGui::GetTime() * 4.0, 2.0 * kPi));
            a1 = a0 + kPi * .5f;
        }
        if (a1 > a0 + 1e-3f)
        {
            d->PathArcTo(c, r, a0, a1);
            d->PathStroke(col, ImDrawFlags_None, w);
            d->AddCircleFilled({c.x + std::cos(a0) * r, c.y + std::sin(a0) * r}, w * .5f, col, 8);
            d->AddCircleFilled({c.x + std::cos(a1) * r, c.y + std::sin(a1) * r}, w * .5f, col, 8);
        }
        break;
    }
    default: {
        const float r = 13 * u;
        for (int i = 0; i < 12; ++i)
        {
            const float a = -kPi * .5f + float(i) * kPi / 6.f;
            d->PathArcTo(c, r, a + .08f, a + kPi / 6.f - .08f, 3);
            d->PathStroke(with_alpha(col, .45f), ImDrawFlags_None, std::max(1.f, 2.5f * u));
        }
        d->AddCircleFilled(c, std::max(1.5f, 2.5f * u), with_alpha(col, .6f), 8);
        break;
    }
    }
}
bool job_card(const char *id, const JobCard &card, ImVec2 size)
{
    const auto &t = tok();
    const auto &bt = brand_tok();
    const float s = sc();
    const float H = size.y > 0 ? size.y : (card.compact ? 46 : 66) * s;
    const float W =
        size.x > 0 ? size.x : std::max(ImGui::GetContentRegionAvail().x + (size.x < 0 ? size.x : 0), 160 * s);
    ImRect bb;
    bool hv = false, pressed = false;
    if (!brand_item(id, {W, H}, &bb, &hv, &pressed, true))
        return false;
    if (card.tooltip && hv)
        ImGui::SetTooltip("%s", card.tooltip);
    if (!ImGui::IsRectVisible(bb.Min, bb.Max))
        return pressed;
    auto *d = ImGui::GetWindowDrawList();
    const float u = H / 70.f;
    ImU32 bg, fg, frame, right, glyph;
    switch (card.style)
    {
    case JobStyle::Tinted:
        bg = mixc(t.bg, bt.orange, .13f);
        fg = bt.orange;
        frame = bt.orange;
        right = mixc(t.bg, bt.orange, .22f);
        glyph = bt.orange;
        break;
    case JobStyle::TwoColour:
        bg = t.panel;
        fg = t.text;
        frame = bt.orange;
        right = bt.orange;
        glyph = bt.white;
        break;
    case JobStyle::Alert:
        bg = bt.orange;
        fg = bt.ink;
        frame = bt.ink;
        right = bt.ink;
        glyph = bt.orange;
        break;
    default:
        bg = t.panel;
        fg = t.text;
        frame = with_alpha(t.text, .75f);
        right = t.raised;
        glyph = t.text;
        break;
    }
    if (hv)
        bg = card.style == JobStyle::Alert ? mixc(bg, bt.white, .08f) : mixc(bg, t.hover, .6f);
    if (card.selected)
        frame = t.accent;
    const float tl = 10 * u, br = 12 * u, block = std::min(90 * u, W * .3f);
    chamfer_fill(d, bb, tl, br, bg);
    {
        ImVec2 q[5] = {{bb.Max.x - block, bb.Min.y},
                       {bb.Max.x, bb.Min.y},
                       {bb.Max.x, bb.Max.y - br},
                       {bb.Max.x - br, bb.Max.y},
                       {bb.Max.x - block, bb.Max.y}};
        d->AddConvexPolyFilled(q, 5, right);
    }
    const Icon mi = card.module != Module::Count ? module_info(card.module).icon : card.icon;
    if (mi != Icon::None)
        draw_icon(d, mi, {bb.Max.x - block * .5f, bb.GetCenter().y}, std::min(block, H) * .52f, glyph);
    if (card.progress >= 0 && card.state == JobState::Running)
    {
        /* thin segmented progress: five cells with hard gaps, partial cell filled to the exact fraction */
        const float ph = std::max(2.f, std::round(2 * s)), sg = std::max(2.f, std::round(3 * s)),
                    x0 = std::round(bb.Min.x + tl), x1 = std::round(bb.Max.x - block - 6 * s),
                    y1 = std::round(bb.Max.y - 4 * u);
        const float cw = (x1 - x0 - sg * 4) / 5.f, f = std::clamp(card.progress, 0.f, 1.f) * 5.f;
        for (int i = 0; i < 5; ++i)
        {
            const float a = std::round(x0 + float(i) * (cw + sg)), b = std::round(a + cw);
            d->AddRectFilled({a, y1 - ph}, {b, y1}, with_alpha(fg, .18f));
            const float k = std::clamp(f - float(i), 0.f, 1.f);
            if (k > 0)
                d->AddRectFilled({a, y1 - ph}, {std::round(a + (b - a) * k), y1}, fg);
        }
    }
    chamfer_frame(d, bb, tl, br, frame, card.selected ? 2 * s : std::max(1.f, 1.6f * u));
    const float gs = card.compact ? H * .62f : 40 * u, gx = bb.Min.x + (card.compact ? H * .5f : 28 * u);
    draw_job_glyph(d, {gx, bb.GetCenter().y}, gs, card.state, card.progress,
                   card.state == JobState::Queued ? with_alpha(fg, .8f) : fg);
    const float tk = std::max(1.f, std::floor(1.6f * u + .5f));
    float x = std::floor(gx + gs * .5f + (card.compact ? 6 : 10) * u);
    const int ticks = card.compact ? 5 : 7;
    for (int i = 0; i < ticks; ++i)
    {
        const bool major = i % 3 == 0;
        const float y0 = bb.Min.y + (major ? 6 : 10) * u,
                    y1 = bb.Max.y - (major ? 10 : 14) * u + (card.compact ? 2 * u : 0);
        d->AddRectFilled({x, y0}, {x + tk, y1}, with_alpha(fg, major ? .8f : .35f));
        x += std::floor(4 * u + .5f);
    }
    const float text_x = x + (card.compact ? 8 : 12) * u;
    const float tc = card.compact ? std::max(12 * s, 15 * u) : std::max(13 * s, 15 * u),
                scap = card.compact ? std::max(8.5f * s, 10 * u) : std::max(9 * s, 10 * u),
                gap = (card.compact ? 6 : 9) * u + 3 * s;
    const float total = tc + (card.subtitle ? gap + scap : 0);
    float ty = bb.Min.y + (H - total) * .5f;
    d->PushClipRect(bb.Min, {bb.Max.x - block - 4 * s, bb.Max.y}, true);
    txt(d, {text_x, ty}, tc, fg, card.title, 3);
    if (card.subtitle)
        txt(d, {text_x, ty + tc + gap}, scap, with_alpha(fg, card.style == JobStyle::Alert ? 1.f : .85f), card.subtitle,
            false);
    if (card.code && !card.compact)
    {
        const float cc = std::max(7.f * s, std::round(9 * u));
        const float cw = txt_w(card.code, cc, 3);
        txt(d, {std::round(bb.Max.x - block - 10 * u - cw), std::round(bb.Min.y + 8 * u)}, cc, with_alpha(fg, .55f),
            card.code, 3);
    }
    d->PopClipRect();
    if (g_grit)
    {
        paint_mottle(d, bb, card.style == JobStyle::Alert ? bt.rank[4] : bt.white, bt.ink,
                     ImHashStr(card.title ? card.title : "job"), card.style == JobStyle::Alert ? .8f : .4f);
        weather(d, bb, card.style == JobStyle::Alert ? t.bg : mixc(bg, t.bg, .7f), bt.bone,
                ImHashStr(card.title ? card.title : "job"), .55f);
    }
    return pressed;
}

// ---------------------------------------------------------------- signage
// Area numerals in Saira Stencil One beside a ticket plate built to them: plate top and bottom are the
// numerals' cap line and baseline. Bone upper panel carries the small print, a painted band below carries
// a small line, a thin rule and the stencil title, right aligned. Edge strip on the left, hatch in the
// band corner, base bar with a tick gap. Paint mottle and one weathering pass cover letters and plate.
void signage(const char *number, const char *title, const char *line2, const char *line3, float height,
             const char *code)
{
    const auto &bt = brand_tok();
    const auto &t = tok();
    const float s = sc();
    if (height <= 0)
        height = 104 * s;
    const float u = height / 130.f;
    const float ncap = std::round(110 * u), ntop = std::round((height - ncap) * .5f);
    const float nw = txt_w(number, ncap, 2);
    const float tcap = std::round(24 * u), l3 = std::max(8.f * s, std::round(10 * u)),
                l2 = std::max(8.5f * s, std::round(11 * u)), cc = std::max(7.f * s, std::round(9 * u));
    const float strip = std::max(2.f, std::round(5 * u)), tr = std::round(22 * u), bl = std::round(12 * u),
                pad = std::round(16 * u), hat = std::round(30 * u);
    const float pw =
        std::round(std::max({380 * u, strip + hat + pad * 2 + std::max(txt_w(title, tcap, 2), txt_w(line3, l3, 3)),
                             strip + pad * 2 + tr + txt_w(line2, l2, 4) + (code ? txt_w(code, cc, 4) + 24 * u : 0.f)}));
    const float gap = std::round(22 * u);
    const float W = nw + gap + pw;
    ImRect bb;
    bool hv, hd;
    if (!brand_item("##signage", {W, height}, &bb, &hv, &hd, false))
        return;
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 o = bb.Min;
    const ImU32 gold = mixc(bt.rank[4], bt.bone, .3f), edge = mixc(bt.orange_deep, bt.ink, .35f);
    txt(d, {o.x, o.y + ntop}, ncap, bt.bone, number, 2);
    const float x0 = std::round(o.x + nw + gap), x1 = x0 + pw, y0 = o.y + ntop, y1 = y0 + ncap,
                split = std::round(y0 + ncap * .30f), xi = x0 + strip;
    {
        const ImVec2 q[6] = {{x0, y0}, {x1 - tr, y0}, {x1, y0 + tr}, {x1, y1}, {x0 + bl, y1}, {x0, y1 - bl}};
        d->AddConvexPolyFilled(q, 6, edge);
    }
    {
        const ImVec2 q[5] = {{xi, y0}, {x1 - tr, y0}, {x1, y0 + tr}, {x1, split}, {xi, split}};
        d->AddConvexPolyFilled(q, 5, bt.bone);
    }
    {
        const int v0 = d->VtxBuffer.Size;
        const ImVec2 q[5] = {
            {xi, split}, {x1, split}, {x1, y1}, {x0 + bl + strip * .6f, y1}, {xi, y1 - bl + strip * .4f}};
        d->AddConvexPolyFilled(q, 5, IM_COL32_WHITE);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(d, v0, d->VtxBuffer.Size, {x0, y1}, {x0 + pw * .7f, split},
                                                      mixc(bt.orange, bt.rank[4], .2f),
                                                      mixc(bt.orange_deep, bt.ink, .35f));
    }
    /* upper panel small print */
    const float row = std::round(y0 + (split - y0 - l2) * .5f);
    if (line2)
        txt(d, {xi + pad, row}, l2, with_alpha(bt.ink, .85f), line2, 4);
    if (code)
    {
        const float cw = txt_w(code, cc, 4);
        txt(d, {std::round(x1 - tr - 8 * u - cw), row + l2 - cc}, cc, with_alpha(bt.ink, .6f), code, 4);
    }
    hatch_corner(d, {xi, split}, hat, std::round(7 * u), with_alpha(mixc(bt.bone, bt.rank[4], .3f), .9f), 1, 1);
    /* band: small line, thin rule, title, right aligned */
    const float xr = x1 - pad;
    const float ty = std::round(y1 - 5 * u - 11 * u - tcap);
    float y = std::round(split + (ty - split - l3 - std::round(6 * u)) * .42f);
    if (line3)
    {
        const float w3 = txt_w(line3, l3, 3);
        txt(d, {std::round(xr - w3), y}, l3, gold, line3, 3);
    }
    y += l3 + std::round(6 * u);
    d->AddRectFilled({std::round(xi + hat + pad * .5f), y}, {xr, y + std::max(1.f, std::round(1.2f * u))}, gold);
    y = ty;
    if (title)
    {
        const float tw = txt_w(title, tcap, 2);
        txt(d, {std::round(xr - tw), y}, tcap, gold, title, 2);
    }
    base_bar(d, x0 + bl + strip, x1, y1, 5 * u, gold, x1 - std::round(64 * u), std::round(22 * u), 2, 12 * u);
    if (g_grit)
    {
        paint_mottle(d, ImRect(xi, split, x1, y1), bt.rank[4], bt.ink, ImHashStr(title ? title : "band"), 1.f);
        paint_mottle(d, ImRect(xi, y0, x1, split), bt.white, mixc(bt.bone, bt.ink, .5f),
                     ImHashStr(line2 ? line2 : "top"), .7f);
    }
    if (g_grit)
        weather(d, ImRect(o, {bb.Max.x, bb.Max.y}), t.bg, bt.bone, ImHashStr(number ? number : "0"), 1.f);
}
}

// ---------------------------------------------------------------- headless gallery page ("brand")
namespace rsr::ui
{
namespace
{
long long g_allocs = 0;
ImGuiMemAllocFunc g_prev_alloc = nullptr;
ImGuiMemFreeFunc g_prev_free = nullptr;
void *g_prev_user = nullptr;
void *count_alloc(size_t n, void *)
{
    ++g_allocs;
    return g_prev_alloc(n, g_prev_user);
}
void count_free(void *p, void *)
{
    g_prev_free(p, g_prev_user);
}
void section(const char *title, float width, const char *sub = nullptr)
{
    auto *d = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float s = sc();
    const float cap = 11 * s;
    d->AddRectFilled({p.x, p.y + 1 * s}, {p.x + 9 * s, p.y + 10 * s}, brand_tok().orange);
    txt(d, {p.x + 20 * s, p.y}, cap, tok().text, title, 3);
    if (sub)
    {
        const float sc8 = 8 * s;
        txt(d, {std::round(p.x + 20 * s + txt_w(title, cap, 3) + 10 * s), p.y + cap - sc8}, sc8, tok().dim, sub, 4);
    }
    d->AddLine({p.x, p.y + cap + 8 * s}, {p.x + width, p.y + cap + 8 * s}, tok().line);
    ImGui::Dummy({width, cap + 16 * s});
}
void brand_page(int variant, int frame)
{
    if (frame == 8)
    {
        ImGui::GetAllocatorFunctions(&g_prev_alloc, &g_prev_free, &g_prev_user);
        ImGui::SetAllocatorFunctions(count_alloc, count_free, nullptr);
        g_allocs = 0;
    }
    if (frame == 10)
    {
        ImGui::SetAllocatorFunctions(g_prev_alloc, g_prev_free, g_prev_user);
        if (g_allocs)
            throw std::runtime_error("ui-kit self-test: brand widgets allocated in steady state (" +
                                     std::to_string(g_allocs) + ")");
    }
    set_brand_grit(variant != 1);
    const float s = sc();
    const auto &t = tok();
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(
        ImGui::GetWindowPos(),
        {ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight()}, t.bg);
    ImGui::SetCursorPos({28 * s, 18 * s});
    {
        const ImVec2 p = ImGui::GetCursorScreenPos();
        draw_re_mark(d, {p.x + 22 * s, p.y + 20 * s}, 46 * s, brand_tok().white, brand_tok().orange);
        txt(d, {p.x + 60 * s, p.y + 8 * s}, 20 * s, brand_tok().white, "RUT", 2);
        txt(d, {p.x + 62 * s, p.y + 33 * s}, 7 * s, brand_tok().orange, "Universal Tool", false);
        txt(d, {p.x + 190 * s, p.y + 12 * s}, 15 * s, t.dim, "Brand kit", false);
        ImGui::Dummy({400 * s, 48 * s});
    }
    const float col_w = 880 * s;
    const float top = ImGui::GetCursorPosY() + 6 * s;
    /* left column */
    ImGui::SetCursorPos({28 * s, top});
    ImGui::BeginChild("bl", {col_w + 4 * s, 900 * s}, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    section("SIGNAGE", col_w);
    signage("01", "RUT 1.0", "Build 2026.12", "ReSource Universal Tool", 120 * s, "SEC 01-A");
    ImGui::Dummy({0, 8 * s});
    section("CAUTION PLATES", col_w);
    state_plate("caution", PlateKind::Caution, "Caution", "Overwrites on save", {0, 0}, "REF RC-01");
    ImGui::SameLine(0, 14 * s);
    state_plate("danger", PlateKind::Danger, "Danger", "Patches engine binary", {0, 0}, "REF EN-07");
    ImGui::Dummy({0, 8 * s});
    section("STATE PLATES", col_w);
    state_plate("access", PlateKind::Access, "Access", "Module ready", {0, 0}, "MOD 04");
    ImGui::SameLine(0, 14 * s);
    state_plate("inactive", PlateKind::Inactive, "Inactive", "Missing game path", {0, 0}, "MOD 11");
    ImGui::Dummy({0, 8 * s});
    section("JOB CARDS", col_w, "Base  Tinted  Two colour  Alert");
    const ImVec2 jc(400 * s, 0);
    JobCard c;
    c.title = "Compile map";
    c.subtitle = "Stage 2 of 4";
    c.state = JobState::Running;
    c.progress = .5f;
    c.module = Module::ReBuild;
    c.code = "JOB 0412";
    job_card("j0", c, jc);
    ImGui::SameLine(0, 10 * s);
    c = JobCard{};
    c.title = "RPAK written";
    c.subtitle = "412 assets";
    c.state = JobState::Done;
    c.module = Module::RePackage;
    c.style = JobStyle::Tinted;
    job_card("j1", c, jc);
    c = JobCard{};
    c.title = "Bank export";
    c.subtitle = "58 percent";
    c.state = JobState::Running;
    c.progress = .58f;
    c.module = Module::ReAudition;
    c.style = JobStyle::TwoColour;
    job_card("j2", c, jc);
    ImGui::SameLine(0, 10 * s);
    c = JobCard{};
    c.title = "Patch failed";
    c.subtitle = "Signature not found";
    c.state = JobState::Failed;
    c.module = Module::ReEngineer;
    c.style = JobStyle::Alert;
    c.code = "ERR 0x1F";
    job_card("j3", c, jc);
    ImGui::Dummy({0, 4 * s});
    c = JobCard{};
    c.title = "ptpov_r97.mdl";
    c.subtitle = "Failed (2)";
    c.state = JobState::Failed;
    c.module = Module::RePort;
    c.compact = true;
    job_card("k0", c, {jc.x, 0});
    ImGui::SameLine(0, 10 * s);
    c = JobCard{};
    c.title = "Convert shaders";
    c.subtitle = "Waiting for compiler";
    c.state = JobState::Running;
    c.module = Module::RePort;
    c.compact = true;
    c.selected = true;
    job_card("k1", c, {jc.x, 0});
    ImGui::EndChild();
    /* right column */
    ImGui::SetCursorPos({(28 + col_w / s + 40) * s, top});
    ImGui::BeginChild("br", {col_w + 4 * s, 900 * s}, 0,
                      ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollbar |
                          ImGuiWindowFlags_NoScrollWithMouse);
    section("HUD PROGRESS", col_w, "Stage colour and rays");
    static const float fr[4] = {.25f, .5f, .75f, 1.f};
    for (int i = 0; i < 4; ++i)
    {
        char id[8];
        std::snprintf(id, sizeof id, "r%d", i);
        progress_ring(id, fr[i], i, 132 * s);
        ImGui::SameLine(0, 14 * s);
    }
    progress_ring("ri", -1, 1, 132 * s);
    ImGui::SameLine(0, 14 * s);
    ImGui::BeginGroup();
    progress_ring("rs0", .6f, 0, 40 * s, Icon::Download);
    progress_ring("rs1", -1, 3, 40 * s, Icon::Wave);
    ImGui::EndGroup();
    ImGui::Dummy({0, 6 * s});
    section("STAGE CHEVRONS 0 TO 6", col_w);
    for (int i = 0; i < 7; ++i)
    {
        stage_chevron(i, 80 * s);
        if (i < 6)
            ImGui::SameLine(0, 14 * s);
    }
    ImGui::SameLine(0, 30 * s);
    ImGui::BeginGroup();
    ImGui::Dummy({0, 20 * s});
    for (int i = 0; i < 7; ++i)
    {
        stage_chevron(i, 24 * s);
        if (i < 6)
            ImGui::SameLine(0, 4 * s);
    }
    ImGui::EndGroup();
    ImGui::Dummy({0, 6 * s});
    section("HAZARD STRIPE DIVIDER", col_w);
    hazard_stripe(col_w, 6 * s);
    ImGui::Dummy({0, 6 * s});
    hazard_stripe(col_w * .5f, 14 * s);
    ImGui::Dummy({0, 8 * s});
    ImGui::Dummy({0, 8 * s});
    section("SMALL STATE PLATES", col_w);
    state_plate("a2", PlateKind::Access, "Ready", "Game found", {0, 40 * s});
    ImGui::SameLine(0, 10 * s);
    state_plate("i2", PlateKind::Inactive, "Offline", "No SDK", {0, 40 * s});
    ImGui::SameLine(0, 10 * s);
    state_plate("c2", PlateKind::Caution, "Caution", "Unsaved", {0, 48 * s});
    ImGui::EndChild();
    set_brand_grit(true);
}
const bool brand_page_registered = (register_test_page("brand", &brand_page), true);
}
}
