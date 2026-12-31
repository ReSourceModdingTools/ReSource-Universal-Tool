#include "engine/effect_thumbnails.hpp"
#include "engine/efct_render.hpp"
#include "engine/efct_material_gpu.hpp"
#include <d3d11.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include "formats/map_particle_precache.hpp"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <map>
#include <set>
#include <thread>

namespace rsr
{
using Microsoft::WRL::ComPtr;
namespace
{
constexpr double kFov = 50, kDegree = 3.14159265358979323846 / 180;
// Half of the picture's height, as the tangent of its angle: the pose takes Source's field of view, which is
// horizontal at 4:3.
const double kHalf = std::tan(kFov * .5 * kDegree) * .75;
// How much light a particle gives the picture.
double light(const EfctParticle &p)
{
    const double w = double(p.radius) * p.radius * p.color[3] * p.render_opacity *
                     std::clamp(std::max({p.color[0], p.color[1], p.color[2]}), 0.f, 1.f);
    return std::isfinite(w) && w > 0 ? w : 0.;
}
std::array<double, 3> forward_of(const EffectShot &shot)
{
    const double sp = std::sin(shot.pitch * kDegree), cp = std::cos(shot.pitch * kDegree);
    return {cp * std::cos(shot.yaw * kDegree), cp * std::sin(shot.yaw * kDegree), -sp};
}
}
EffectPeak effect_peak(const EfctProgram &program)
{
    EffectPeak out;
    std::vector<std::pair<double, std::size_t>> counts;
    std::vector<double> lights;
    for (const double t : efct_sample_times(program))
    {
        const auto sample = sample_efct(program, t);
        counts.push_back({t, sample.particles.size()});
        lights.push_back(0);
        for (const auto &p : sample.particles)
            lights.back() += light(p);
        if (counts.back().second > out.particles)
        {
            out.particles = counts.back().second;
            out.time = t;
        }
    }
    out.first = out.last = out.time;
    for (const auto &[t, n] : counts)
        if (n * 4 >= out.particles && n)
        {
            out.first = std::min(out.first, t);
            out.last = std::max(out.last, t);
        }
    const double most = lights.empty() ? 0 : *std::max_element(lights.begin(), lights.end());
    out.dark = out.last;
    for (std::size_t i = 0; i < counts.size(); ++i)
        if (lights[i] > 0 && lights[i] * 10 >= most)
            out.dark = std::max(out.last, counts[i].first);
    return out;
}
std::optional<EffectShot> effect_shot(const EfctProgram &program, double time, float pitch)
{
    const auto sample = sample_efct(program, time);
    EffectShot out;
    out.pitch = pitch;
    double total = 0, spread = 0, radius = 0;
    for (const auto &p : sample.particles)
    {
        const double w = light(p);
        total += w;
        radius += w * p.radius;
        for (std::size_t i = 0; i < 3; ++i)
            out.middle[i] += w * p.center[i];
    }
    if (total <= 0)
        return std::nullopt;
    for (auto &v : out.middle)
        v /= total;
    for (const auto &p : sample.particles)
        for (std::size_t i = 0; i < 3; ++i)
            spread += light(p) * (p.center[i] - out.middle[i]) * (p.center[i] - out.middle[i]);
    out.radius = std::sqrt(spread / total) * 1.5 + radius / total * .75;
    out.distance = out.radius / std::sin(std::atan(kHalf));
    if (!std::isfinite(out.distance) || out.distance <= 0)
        return std::nullopt;
    return out;
}
void aim_scene(HWND view, const EffectShot &shot)
{
    const auto forward = forward_of(shot);
    // A huge effect seen through a long lens would put the camera where the renderer cannot follow.
    const double off = std::max({std::abs(shot.middle[0]), std::abs(shot.middle[1]), std::abs(shot.middle[2])});
    const double room = std::max(EfctSpriteCommonView::kCameraReach - off, 1.) * .99;
    const double lens = std::min(double(shot.lens), room / shot.distance);
    std::array<float, 3> origin{};
    for (std::size_t i = 0; i < 3; ++i)
        origin[i] = float(shot.middle[i] - forward[i] * shot.distance * lens);
    set_scene_camera_pose(view, origin, {shot.pitch, shot.yaw, 0},
                          float(2 * std::atan(std::tan(kFov * .5 * kDegree) / lens) / kDegree));
}
void frame_effect(HWND view, const EfctProgram &program, double time, float pitch)
{
    if (const auto shot = effect_shot(program, time, pitch))
        aim_scene(view, *shot);
}
double EffectImpression::appeal() const
{
    const double high = std::max({color[0], color[1], color[2]}), low = std::min({color[0], color[1], color[2]});
    return detail * lit * (1 - lit) * (1 - lit) * (.25 + (high > 0 ? (high - low) / high : 0));
}
namespace
{
EffectImpression impression_of(const std::uint8_t *pixels, std::size_t pitch, unsigned width, unsigned height)
{
    EffectImpression out;
    std::size_t lit = 0;
    for (unsigned y = 0; y < height; ++y)
    {
        const auto *row = pixels + std::size_t(y) * pitch;
        for (unsigned x = 0; x < width; ++x, row += 4)
            if (std::max({row[0], row[1], row[2]}) >= 64) // clearly above the backdrop
            {
                ++lit;
                if (x)
                    out.detail += std::abs(int(row[0]) + row[1] + row[2] - row[-4] - row[-3] - row[-2]) / 765.;
                for (std::size_t i = 0; i < 3; ++i)
                    out.color[i] += row[i] / 255.;
            }
    }
    for (auto &v : out.color)
        v /= double(std::max<std::size_t>(1, lit));
    out.detail /= double(std::max<std::size_t>(1, lit));
    out.lit = double(lit) / double(std::max<std::size_t>(1, std::size_t(width) * height));
    return out;
}
}
EffectImpression effect_impression(const SceneReadback &image)
{
    return impression_of(image.rgba.data(), std::size_t(image.width) * 4, image.width, image.height);
}
std::optional<SceneReadback> read_picture(ID3D11Device *device, ID3D11DeviceContext *context, ID3D11Texture2D *texture)
{
    D3D11_TEXTURE2D_DESC desc{};
    texture->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM && desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB &&
        desc.Format != DXGI_FORMAT_R8G8B8A8_TYPELESS)
        return std::nullopt;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ComPtr<ID3D11Texture2D> copy;
    D3D11_MAPPED_SUBRESOURCE map{};
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &copy)))
        return std::nullopt;
    context->CopyResource(copy.Get(), texture);
    if (FAILED(context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map)))
        return std::nullopt;
    SceneReadback out{desc.Width, desc.Height, {}};
    const std::size_t row = std::size_t(desc.Width) * 4;
    out.rgba.resize(row * desc.Height);
    for (std::size_t y = 0; y < desc.Height; ++y)
        std::copy_n(static_cast<const std::uint8_t *>(map.pData) + y * map.RowPitch, row, out.rgba.data() + y * row);
    context->Unmap(copy.Get(), 0);
    return out;
}

namespace
{
constexpr unsigned kPicture = 512;                       // twice the largest card
constexpr COLORREF kDark = RGB(10, 11, 14);              // the backdrop of the effect previews
constexpr COLORREF kPale = RGB(96, 100, 108);            // for smoke that is darker than the dark one
constexpr int kSeen = 10;                                // a pixel this far from the empty backdrop shows something
constexpr std::size_t kSeenPixels = kPicture;            // a finished picture with fewer is a speck nobody can see
constexpr std::size_t kReadablePixels = kPicture * kPicture / 64; // enough to be recognised on a card
constexpr unsigned kChecks = 12;
// What a picture shows beyond the empty backdrop: how many pixels, and where most of the difference lies.
struct Seen
{
    std::size_t pixels = 0;
    double x = 0, y = 0, half = 0; // middle and half size, -1..1 over the picture
    bool cut = false;              // reaches over the edge
    int peak = 0;                  // how far its brightest part is from the backdrop, 0..255
    bool any() const
    {
        return pixels >= 4;
    }
};
Seen seen(const SceneReadback &image, const SceneReadback &empty)
{
    Seen out;
    if (image.rgba.size() != empty.rgba.size() || image.rgba.empty())
        return out;
    std::vector<double> columns(image.width), rows(image.height);
    std::array<std::size_t, 256> levels{};
    double total = 0;
    std::size_t edge = 0;
    for (unsigned y = 0; y < image.height; ++y)
        for (unsigned x = 0; x < image.width; ++x)
        {
            const std::size_t at = (std::size_t(y) * image.width + x) * 4;
            int most = 0;
            for (std::size_t i = 0; i < 3; ++i)
                most = std::max(most, std::abs(int(image.rgba[at + i]) - int(empty.rgba[at + i])));
            if (most < kSeen)
                continue;
            ++out.pixels;
            ++levels[std::size_t(most)];
            edge += !x || !y || x + 1 == image.width || y + 1 == image.height;
            columns[x] += most;
            rows[y] += most;
            total += most;
        }
    if (!out.pixels)
        return out;
    std::size_t above = 0;
    for (out.peak = 255; out.peak > 0 && (above += levels[std::size_t(out.peak)]) * 50 < out.pixels;)
        --out.peak;
    // The faint outer hundredth on each side does not count: a glow would push the camera away.
    const auto range = [&](const std::vector<double> &line) {
        double sum = 0;
        std::size_t low = 0, high = line.size() - 1;
        for (std::size_t i = 0; i < line.size(); ++i)
        {
            const double before = sum;
            sum += line[i];
            if (before < total * .01 && sum >= total * .01)
                low = i;
            if (before < total * .99 && sum >= total * .99)
                high = i;
        }
        const double n = double(line.size());
        return std::pair(double(low) / n * 2 - 1, double(high + 1) / n * 2 - 1);
    };
    const auto [left, right] = range(columns);
    const auto [top, bottom] = range(rows);
    out.x = (left + right) / 2;
    out.y = -(top + bottom) / 2;
    out.half = std::max(right - left, bottom - top) / 2;
    out.cut = edge * 16 > std::size_t(image.width + image.height) * 2;
    return out;
}
// What the renderer draws of an effect at a time: where, how large, and how much light it gives.
struct Moment
{
    double time = 0, light = 0, flat = 0; // flat: the part of the light that lies on the ground
    std::size_t parts = 0;
    std::optional<EffectShot> shot, close; // all of it; its strongest part alone
    bool same(const Moment &o) const
    {
        return light == o.light && parts == o.parts && shot.has_value() == o.shot.has_value() &&
               (!shot || (shot->middle == o.shot->middle && shot->distance == o.shot->distance));
    }
};
// What the host does with the effect. Effects that need more than a place are given it when they show nothing without:
// control points hold beam ends, colours of 0 to 255 and scales of 0 to 1; trails and drips need motion (a sprint).
struct Setup
{
    std::array<float, 3> points{}, velocity{};
};
constexpr Setup kSetups[]{{}, {{255, 255, 255}, {}}, {{1, 1, 1}, {}}, {{}, {300, 0, 0}}};
Moment moment(const EfctProgram &program, std::span<const EfctMaterialBinding> materials, const Setup &setup, double time,
              const std::function<float(const std::string &)> &model_radius)
{
    Moment out;
    out.time = time;
    EfctRenderOptions options;
    options.time = time;
    options.skip_unresolved_materials = true;
    options.other_points = setup.points;
    options.velocity = setup.velocity;
    const auto frame = make_efct_render_frame(program, materials, options);
    struct Part
    {
        std::array<double, 3> at;
        double radius, light;
    };
    std::vector<Part> parts;
    const auto part = [&](std::array<double, 3> at, double radius, const std::array<float, 4> &color, bool flat) {
        const double shine = std::clamp(double(std::max({color[0], color[1], color[2]})), .02, 1.);
        const double w = radius * radius * color[3] * shine;
        if (!std::isfinite(at[0] + at[1] + at[2] + w) || w <= 0)
            return;
        parts.push_back({at, radius, w});
        out.light += w;
        out.flat += flat ? w : 0;
    };
    for (const auto &batch : frame.snapshot.batches)
    {
        if (batch.suppressDraw)
            continue;
        // The renderer's axes: height is second.
        for (const auto &p : batch.sprites)
            part({p.center[0], p.center[2], p.center[1]}, std::hypot(p.halfWidth, p.halfHeight), p.rgba,
                 p.orientedBasis && std::abs(p.orientedBasis->right[1]) < .3f && std::abs(p.orientedBasis->up[1]) < .3f);
        for (const auto &p : batch.trails)
        {
            const double length = std::hypot(p.centerSource[0] - p.previousSource[0], p.centerSource[1] - p.previousSource[1],
                                             p.centerSource[2] - p.previousSource[2]) *
                                  p.inverseDt * p.trailLength;
            part({p.centerSource[0], p.centerSource[1], p.centerSource[2]},
                 std::max(double(p.fullWidth), std::isfinite(length) ? length : 0) * .5, p.rgba, false);
        }
    }
    for (const auto &rope : frame.extra.ropes)
        for (const auto &p : rope.points)
            part({p.position[0], p.position[1], p.position[2]}, p.radius, p.rgba, false);
    for (const auto &p : frame.extra.lights)
        part({p.position[0], p.position[1], p.position[2]}, p.radius, {p.color[0], p.color[1], p.color[2], 1}, false);
    for (const auto &p : frame.extra.models)
        if (const float radius = model_radius(p.model); radius > 0)
            part({p.origin[0], p.origin[1], p.origin[2]}, double(radius) * p.scale, p.tint, false);
    out.parts = parts.size();
    if (parts.empty())
        return out;
    EffectShot shot;
    double radius = 0, spread = 0;
    for (const auto &p : parts)
    {
        radius += p.light * p.radius;
        for (std::size_t i = 0; i < 3; ++i)
            shot.middle[i] += p.light * p.at[i];
    }
    for (auto &v : shot.middle)
        v /= out.light;
    for (const auto &p : parts)
        for (std::size_t i = 0; i < 3; ++i)
            spread += p.light * (p.at[i] - shot.middle[i]) * (p.at[i] - shot.middle[i]);
    shot.distance = (std::sqrt(spread / out.light) * 1.5 + radius / out.light * .75) / std::sin(std::atan(kHalf));
    if (!std::isfinite(shot.distance) || shot.distance <= 0)
        return out;
    const auto &most = *std::ranges::max_element(parts, {}, &Part::light);
    out.shot = out.close = shot;
    out.close->middle = most.at;
    out.close->distance = most.radius * 1.5 / kHalf;
    return out;
}
}
struct EffectStillRenderer::State
{
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    HWND view = nullptr;
    std::shared_ptr<const std::vector<Package>> packages;
    std::map<std::string, std::pair<const Package *, const Asset *>, std::less<>> effects; // first definition wins
    std::map<std::string, const Package *, std::less<>> materials; // lower case names
    std::shared_ptr<const SceneEffectPreparation> prepared;
    std::map<std::pair<COLORREF, unsigned>, SceneReadback> empty; // backdrop colour and squares
    std::map<std::string, SceneEffectModelInfo> models;
    State()
    {
        const D3D_FEATURE_LEVEL want[] = {D3D_FEATURE_LEVEL_11_0};
        const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                             want, 1, D3D11_SDK_VERSION, &device, nullptr, &context);
        if (FAILED(hr))
            throw Error("The graphics card gave no device for effect pictures (0x" + hex(std::uint32_t(hr)) + ")");
        view = create_offscreen_scene_view(HWND_MESSAGE, 0, device.Get());
        if (!view)
            throw Error("Effect pictures: " + std::string(scene_creation_error()));
        set_scene_camera(view, SceneCameraMode::free_roam);
        set_scene_orientation_helpers(view, false, false);
        set_scene_loop(view, false);
        set_scene_playing(view, false);
        set_scene_still(view, {});
    }
    ~State()
    {
        if (view)
        {
            clear_scene_view(view);
            DestroyWindow(view);
        }
        // What the context still has bound or queued would keep its memory.
        context->ClearState();
        context->Flush();
    }
    static std::string hex(std::uint32_t v)
    {
        char text[16];
        std::snprintf(text, sizeof text, "%08X", v);
        return text;
    }
    void use(const std::shared_ptr<const std::vector<Package>> &set)
    {
        if (packages == set)
            return;
        clear_scene_view(view);
        prepared.reset();
        effects.clear();
        materials.clear();
        models.clear();
        packages = set;
        for (const auto &package : *packages)
            for (const auto &asset : package.assets)
                if (asset.type == "efct")
                    effects.try_emplace(asset.name, &package, &asset);
                else if (asset.type == "matl")
                    materials.try_emplace(lower(asset.name), &package);
    }
    // The view's picture once every shader it needs is there.
    SceneReadback shoot()
    {
        for (int settled = 0; settled < 2;)
        {
            if (!render_scene_canvas(view, kPicture, kPicture))
                throw Error("The preview drew nothing: " + scene_view_status(view).blocker);
            if (scene_views_compiling())
            {
                settled = 0;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
            else
                ++settled;
        }
        return read_scene_view(view);
    }
    const SceneReadback &backdrop(COLORREF color, unsigned checks)
    {
        auto &image = empty[{color, checks}];
        if (image.rgba.empty())
        {
            clear_scene_view(view);
            set_scene_background(view, color);
            set_scene_still(view, {.checks = checks});
            image = shoot();
        }
        return image;
    }
};
EffectStillRenderer::EffectStillRenderer() : state(std::make_unique<State>()) {}
EffectStillRenderer::~EffectStillRenderer() = default;
void EffectStillRenderer::release_materials()
{
    clear_scene_view(state->view);
    state->prepared.reset();
    state->effects.clear();
    state->materials.clear();
    state->models.clear();
    state->packages.reset();
}
EffectStill EffectStillRenderer::draw(const std::string &effect, std::shared_ptr<const std::vector<Package>> packages)
{
    auto &s = *state;
    EffectStill out;
    if (!packages)
        packages = std::make_shared<const std::vector<Package>>();
    s.use(packages);
    const auto held = s.effects.find(effect);
    if (held == s.effects.end())
    {
        out.reason = "This effect is in none of the installed packages.";
        return out;
    }
    const auto [package, asset] = held->second;
    out.packages.push_back(package->path);
    bool has_materials = true;
    try
    {
        for (const auto &alternatives : map::efct_provider_references(*package, *asset).materials)
        {
            const Package *holder = nullptr;
            for (const auto &name : alternatives)
                if (const auto found = s.materials.find(lower(name)); !holder && found != s.materials.end())
                    holder = found->second;
            has_materials = has_materials && holder;
            if (holder && std::ranges::find(out.packages, holder->path) == out.packages.end())
                out.packages.push_back(holder->path);
        }
    }
    catch (const std::exception &)
    {
        // Reading the effect below says what is wrong with it.
    }
    std::shared_ptr<const EfctProgram> program;
    try
    {
        auto compiled = compile_efct(inspect_efct(*package, *asset), *packages);
        program = std::move(compiled.program);
        if (!program)
            out.detail = compiled.blocker;
    }
    catch (const std::exception &e)
    {
        out.detail = e.what();
    }
    if (!program)
    {
        out.reason = "The preview cannot play this effect.";
        return out;
    }
    const SceneEffectModelInfo *broken_model = nullptr; // of the models this effect draws
    bool lives = false;      // it puts out something at some time
    try
    {
        (void)s.backdrop(kDark, 0);
        (void)s.backdrop(kPale, 0);
        (void)s.backdrop(kDark, kChecks);
        s.prepared = prepare_scene_effect(s.device.Get(), program, packages, *packages, false, s.prepared);
        set_scene_effect(s.view, program, packages, *packages, asset->guid, s.prepared);
        set_scene_playing(s.view, false);
        set_scene_orientation_helpers(s.view, false, false);
        const auto status = scene_view_status(s.view);
        out.detail = status.blocker;
        if (!status.ready)
        {
            out.reason = "The preview cannot draw this effect.";
            return out;
        }
        std::vector<EfctMaterialBinding> materials;
        const auto info = efct_program_info(*program);
        bool bends = false;
        for (const auto &layer : info.layers)
        {
            materials.push_back(
                s.prepared->library->resolve(layer.material, layer.trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite));
            bends = bends || (materials.back() && materials.back().facade().refraction);
        }
        const auto model_radius = [&](const std::string &name) {
            auto found = s.models.find(name);
            if (found == s.models.end())
                found = s.models.emplace(name, scene_effect_model(s.view, name)).first;
            if (!found->second.error.empty())
                broken_model = &found->second;
            return found->second.radius;
        };
        struct Look
        {
            COLORREF color;
            unsigned checks = 0;
            float lens = 1, brightness = 1;
            bool close = false;
        };
        // Dark smoke needs a paler backdrop, heat haze something behind it, and some effects fade out near the camera,
        // are spread too thin to see at once, or are very dim.
        std::vector<Look> looks{{kDark}, {kPale}};
        if (bends)
            looks.push_back({kDark, kChecks});
        looks.insert(looks.end(), {{kDark, 0, 16}, {kDark, 0, 1, 1, true}, {kPale, 0, 1, 1, true}, {kDark, 0, 1, 32}});
        std::vector<Moment> plain;
        for (const auto &setup : kSetups)
        {
            // When it gives most light, the middle of the time it is bright, and when most of it is there.
            std::vector<Moment> moments;
            for (const double t : efct_sample_times(*program))
                if (auto m = moment(*program, materials, setup, t, model_radius); m.shot)
                    moments.push_back(m);
            if (moments.empty())
                continue;
            lives = true;
            if (std::ranges::equal(moments, plain, &Moment::same))
                continue; // this effect does not use what the setup changes
            if (&setup == kSetups)
                plain = moments;
            std::vector<const Moment *> tries;
            const auto add = [&](const Moment &m) {
                if (std::find(tries.begin(), tries.end(), &m) == tries.end())
                    tries.push_back(&m);
            };
            const auto &brightest = *std::ranges::max_element(moments, {}, &Moment::light);
            std::vector<const Moment *> bright;
            for (const auto &m : moments)
                if (m.light * 2 >= brightest.light)
                    bright.push_back(&m);
            add(brightest);
            add(*bright[bright.size() / 2]);
            add(*std::ranges::max_element(moments, {}, &Moment::parts));
            const std::size_t likely = tries.size();
            for (const auto &m : moments)
                add(m);
            // Rings and scorch marks lie on the ground: look down on them. A beam goes to where the points are: from its side.
            const float pitch = float(8 + 47 * brightest.flat / brightest.light), yaw = &setup == kSetups ? 35.f : -45.f;
            EffectStill kept;
            std::size_t most = 0;
            for (const auto &look : looks)
            {
                const auto &empty = s.empty.at({look.color, look.checks});
                SceneStill still{setup.points, setup.velocity, look.brightness, look.checks};
                set_scene_background(s.view, look.color);
                set_scene_still(s.view, still);
                double best = -1;
                std::optional<EffectShot> shot;
                Seen shown;
                for (std::size_t i = 0; i < tries.size() && (i < likely || best < 0); ++i)
                {
                    auto from = look.close ? tries[i]->close : tries[i]->shot;
                    from->pitch = pitch;
                    from->yaw = yaw;
                    from->lens = look.lens;
                    aim_scene(s.view, *from);
                    seek_scene_view(s.view, tries[i]->time);
                    auto image = s.shoot();
                    const auto what = seen(image, empty);
                    if (!what.any())
                        continue;
                    const double score =
                        effect_impression(image).appeal();
                    if (score <= best)
                        continue;
                    best = score;
                    shot = from;
                    shown = what;
                    out.image = std::move(image);
                    out.time = tries[i]->time;
                }
                if (!shot)
                    continue;
                // Move the camera until what is seen fills the picture, and bring a dim effect up to where it reads.
                seek_scene_view(s.view, out.time);
                for (int pass = 0; pass < 8; ++pass)
                {
                    const bool centred = std::abs(shown.x) < .1 && std::abs(shown.y) < .1;
                    const bool framed = centred && shown.half > .7 && shown.half < .92 && !shown.cut;
                    const bool dim = look.color == kDark && !look.checks && shown.peak < 90 && still.brightness < 256;
                    if (framed && !dim)
                        break;
                    auto next = *shot;
                    if (!framed)
                    {
                        const auto forward = forward_of(*shot);
                        const std::array<double, 3> right{std::sin(shot->yaw * kDegree), -std::cos(shot->yaw * kDegree), 0};
                        const std::array<double, 3> up{right[1] * forward[2] - right[2] * forward[1],
                                                       right[2] * forward[0] - right[0] * forward[2],
                                                       right[0] * forward[1] - right[1] * forward[0]};
                        for (std::size_t i = 0; i < 3; ++i)
                            next.middle[i] += (right[i] * shown.x + up[i] * shown.y) * kHalf * shot->distance;
                        next.distance *= shown.cut && shown.half > .8 ? 2. : std::max(shown.half / .82, .1);
                    }
                    auto lit = still;
                    if (dim)
                        lit.brightness = std::min(still.brightness * float(std::pow(130. / shown.peak, 2)), 256.f);
                    set_scene_still(s.view, lit);
                    aim_scene(s.view, next);
                    auto image = s.shoot();
                    const auto what = seen(image, empty);
                    if (!what.any())
                        break;
                    shot = next;
                    still = lit;
                    shown = what;
                    out.image = std::move(image);
                }
                // Sparks far apart stay specks however they are framed: 1 of them up close says more.
                if (shown.pixels >= kSeenPixels && shown.pixels > most)
                {
                    most = shown.pixels;
                    kept = std::move(out);
                    out.packages = kept.packages;
                    kept.kind = EffectPictureKind::Drawn;
                    kept.reason.clear();
                    kept.detail.clear();
                }
                out.image = {};
                if (most >= kReadablePixels)
                    return kept;
            }
            if (most)
                return kept;
        }
        out.image = {};
    }
    catch (const std::exception &e)
    {
        out.detail = e.what();
        out.reason = "The preview cannot draw this effect.";
        return out;
    }
    if (!out.detail.empty())
    {
        out.reason = has_materials
                         ? "The preview cannot draw this effect's material."
                         : "The installed game does not have this effect's material.";
        return out;
    }
    if (broken_model)
    {
        out.detail = broken_model->error;
        out.reason = broken_model->found ? "The preview cannot draw this effect's model."
                                         : "The installed game does not have this effect's model.";
        return out;
    }
    out.kind = EffectPictureKind::Nothing;
    out.reason = lives ? "Nothing to see: this effect stays invisible on its own."
                       : "Nothing to see: this effect puts out nothing on its own.";
    return out;
}
}
