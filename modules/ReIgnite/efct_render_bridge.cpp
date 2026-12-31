#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "formats/efct_program_internal.hpp"
#include "engine/efct_render.hpp"
#include "engine/efct_material_gpu.hpp"
#include <modules/ReIgnite/core/render/preview/efct_layer_snapshot.h>
#include <algorithm>

// Reuses the authored Alpha collection ordering, geometry conversion and material
// gates. No diagnostic geometry, replacement textures or synthetic visibility.
// (Native-runtime rope/decal/light items use preview fallback textures; see below.)
namespace rsr
{
namespace
{
// ---- Native runtime extra draw kinds (efct_native_ops_render.h) ----------------
// Ropes and decals are converted into oriented sprite quads drawn with their
// renderer's carrier-layer material (or a scene-supplied fallback texture when
// that material does not resolve); lights become additive glow billboards.
// Models are drawn by the scene (scene_view.cpp) from EfctRenderFrame::extra.
using NativeVec3 = std::array<float, 3>;
// Source XYZ -> preview XZY.
NativeVec3 preview_axes(const NativeVec3 &s)
{
    return {s[0], s[2], s[1]};
}
NativeVec3 nsub(const NativeVec3 &a, const NativeVec3 &b)
{
    return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
NativeVec3 nadd(const NativeVec3 &a, const NativeVec3 &b)
{
    return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
NativeVec3 nmul(const NativeVec3 &a, float k)
{
    return {a[0] * k, a[1] * k, a[2] * k};
}
float ndot(const NativeVec3 &a, const NativeVec3 &b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
NativeVec3 ncross(const NativeVec3 &a, const NativeVec3 &b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
bool nnormalize(NativeVec3 &v)
{
    const float l = std::sqrt(ndot(v, v));
    if (!(l > 1e-6f) || !std::isfinite(l))
        return false;
    v = nmul(v, 1.f / l);
    return true;
}
enum class NativeLayerKind
{
    Particles,
    Rope,
    Decal
};
NativeLayerKind native_layer_kind(const EfctNative::Program &n, std::size_t layer)
{
    if (layer >= n.layers.size())
        return NativeLayerKind::Particles;
    const auto &l = n.layers[layer];
    if (l.instance >= n.instances.size())
        return NativeLayerKind::Particles;
    const auto &inst = n.instances[l.instance];
    if (inst.element >= n.elements.size())
        return NativeLayerKind::Particles;
    const auto &renderers = n.elements[inst.element].groups[std::size_t(EfctNative::Group::Renderer)];
    if (l.renderer >= renderers.size())
        return NativeLayerKind::Particles;
    const auto name = EfctNative::NormalizeName(renderers[l.renderer].name);
    return name == "render rope"  ? NativeLayerKind::Rope
           : name == "emit decal" ? NativeLayerKind::Decal
                                  : NativeLayerKind::Particles;
}
std::array<float, 4> styled(const std::array<float, 4> &c, const EfctPreviewLayer::Style &style, float alphaScale = 1)
{
    std::array<float, 4> out{};
    for (std::size_t i = 0; i < 4; ++i)
    {
        const float v = c[i] * style.rgba[i] * (i == 3 ? alphaScale : 1.f);
        out[i] = std::isfinite(v) ? std::clamp(v, 0.f, i == 3 ? 1.f : 4.f) : 0.f;
    }
    return out;
}
// Camera-facing strip through the ordered rope points: Catmull-Rom subdivision
// (subdivisions per span), one oriented quad per piece. U runs across the width,
// V along the length; pieces are split at integer V so the clamped sampler tiles.
void append_rope(std::vector<EfctPreviewGeometry::Sprite> &out, const EfctNativeDraw::Rope &rope, float materialWidth,
                 const EfctPreviewLayer::Style &style, const std::optional<NativeVec3> &eye)
{
    const auto &pts = rope.points;
    if (pts.size() < 2)
        return;
    const int sub = std::clamp(rope.subdivisions, 1, 32);
    struct Node
    {
        NativeVec3 p;
        float r;
        std::array<float, 4> c;
    };
    std::vector<Node> line;
    line.reserve(pts.size() * std::size_t(sub) + 1);
    for (std::size_t i = 0; i + 1 < pts.size(); ++i)
    {
        const auto &p0 = pts[i ? i - 1 : i].position;
        const auto &p1 = pts[i].position;
        const auto &p2 = pts[i + 1].position;
        const auto &p3 = pts[i + 2 < pts.size() ? i + 2 : i + 1].position;
        for (int s = 0; s < sub; ++s)
        {
            const float t = float(s) / float(sub), t2 = t * t, t3 = t2 * t;
            NativeVec3 p{};
            for (std::size_t a = 0; a < 3; ++a)
                p[a] = .5f * (2 * p1[a] + (p2[a] - p0[a]) * t + (2 * p0[a] - 5 * p1[a] + 4 * p2[a] - p3[a]) * t2 +
                              (3 * p1[a] - p0[a] - 3 * p2[a] + p3[a]) * t3);
            std::array<float, 4> c{};
            for (std::size_t k = 0; k < 4; ++k)
                c[k] = pts[i].rgba[k] + (pts[i + 1].rgba[k] - pts[i].rgba[k]) * t;
            line.push_back({p, pts[i].radius + (pts[i + 1].radius - pts[i].radius) * t, c});
        }
    }
    line.push_back({pts.back().position, pts.back().radius, pts.back().rgba});
    const float width = materialWidth > 0 ? materialWidth : 1.f;
    const float vPerUnit = rope.vPerUnit > 0 ? rope.vPerUnit : 1.f / (std::max(rope.texelSize, 1e-6f) * width);
    double v = double(rope.scrollRate) * rope.time + double(rope.textureOffset) / width;
    v -= std::floor(v);
    if (!std::isfinite(v))
        v = 0;
    for (std::size_t i = 0; i + 1 < line.size(); ++i)
    {
        const auto &a = line[i];
        const auto &b = line[i + 1];
        NativeVec3 dir = nsub(b.p, a.p);
        const float length = std::sqrt(ndot(dir, dir));
        if (!nnormalize(dir))
            continue;
        const NativeVec3 mid = nmul(nadd(a.p, b.p), .5f);
        NativeVec3 toEye = eye ? nsub(*eye, mid) : NativeVec3{0, 0, 1};
        NativeVec3 side = ncross(dir, toEye);
        if (!nnormalize(side))
        {
            side = ncross(dir, NativeVec3{0, 0, 1});
            if (!nnormalize(side))
            {
                side = ncross(dir, NativeVec3{1, 0, 0});
                if (!nnormalize(side))
                    continue;
            }
        }
        const double dv = double(std::min(length, 300.f)) * vPerUnit; // GPU path caps the segment length at 300 for V
        const double v1 = v + dv;
        std::vector<double> cuts{0.};
        if (dv > 1e-9)
            for (double k = std::floor(v) + 1; k < v1 && cuts.size() < 64; k += 1)
                cuts.push_back((k - v) / dv);
        cuts.push_back(1.);
        const float halfWidth = .5f * (a.r + b.r) * style.halfExtentPerRadius;
        if (!(halfWidth > 0))
            continue;
        std::array<float, 4> c{};
        for (std::size_t k = 0; k < 4; ++k)
            c[k] = .5f * (a.c[k] + b.c[k]);
        for (std::size_t piece = 0; piece + 1 < cuts.size(); ++piece)
        {
            const double ta = cuts[piece], tb = cuts[piece + 1];
            if (tb - ta < 1e-6)
                continue;
            const double va = v + dv * ta, vb = v + dv * tb, base = std::floor(va + 1e-7);
            const NativeVec3 center = nadd(a.p, nmul(dir, float(length * (ta + tb) * .5)));
            EfctPreviewGeometry::Sprite sprite{preview_axes(center),
                                               halfWidth,
                                               float(length * (tb - ta) * .5),
                                               0.f,
                                               styled(c, style),
                                               {0.f, float(va - base), 1.f, float(std::min(1., vb - base))}};
            sprite.orientedBasis = EfctPreviewGeometry::Basis{preview_axes(side), preview_axes(dir)};
            out.push_back(std::move(sprite));
        }
        v = v1 - std::floor(v1);
    }
}
// World decal quad (preview world = ground plane z=0, so the quad lies exactly on the
// traced surface; the passed normal only orients the texture basis, as on a brush face).
// Size: width/height = mapping width/height * $decalScale * radius;
// $decalScale is not exposed by the preview material, taken as 1 (unverified).
// Basis: the operator's random S axis, else Source's floor default S = world +X (unverified).
void append_decal(std::vector<EfctPreviewGeometry::Sprite> &out, const EfctNativeDraw::Decal &decal,
                  const EfctPreviewLayer::Style &style, float mapWidth, float mapHeight)
{
    const NativeVec3 n{0, 0, 1};
    NativeVec3 s = decal.hasSAxis ? decal.saxis : NativeVec3{1, 0, 0};
    s = nsub(s, nmul(n, ndot(s, n)));
    if (!nnormalize(s))
        s = {1, 0, 0};
    const NativeVec3 t = ncross(n, s);
    const float k = style.halfExtentPerRadius * decal.radius;
    const float halfW = mapWidth > 0 && mapHeight > 0 ? .5f * mapWidth * k : k,
                halfH = mapWidth > 0 && mapHeight > 0 ? .5f * mapHeight * k : k;
    if (!(halfW > 0) || !(halfH > 0) || !std::isfinite(halfW) || !std::isfinite(halfH))
        return;
    EfctPreviewGeometry::Sprite sprite{
        preview_axes(nadd(decal.position, nmul(n, .1f))), halfW, halfH, 0.f, styled(decal.rgba, style), {0, 0, 1, 1}};
    sprite.orientedBasis = EfctPreviewGeometry::Basis{preview_axes(s), preview_axes(t)};
    out.push_back(std::move(sprite));
}
EfctPreviewDraw::SnapshotBatch plain_batch(std::vector<EfctPreviewGeometry::Sprite> sprites,
                                           ID3D11ShaderResourceView *texture, bool additive, double clock)
{
    EfctPreviewDraw::SnapshotBatch batch;
    batch.visibilityClock = clock;
    batch.sprites = std::move(sprites);
    batch.rgbaTexture = texture;
    batch.blend = additive ? EfctPreviewDraw::Blend::PremultipliedAdd : EfctPreviewDraw::Blend::PremultipliedOver;
    batch.depthFeatherScale = 0;
    batch.sortBackToFront = !additive;
    return batch;
}
EfctNative::Environment native_environment(const EfctRenderOptions &options)
{
    EfctNative::Environment env;
    env.lighting = options.lighting;
    env.groundHeight = options.ground_height;
    if (options.camera_source)
    {
        env.player = *options.camera_source;
        env.playerFromViewer = true;
    }
    if (options.camera_forward_source)
        env.playerForward = *options.camera_forward_source;
    if (options.has_view)
    {
        env.hasView = true;
        env.worldToView = options.world_to_view;
        env.worldToClip = options.world_to_clip;
        env.screenWidth = options.screen_width;
        env.screenHeight = options.screen_height;
        env.fovDegrees = options.fov_degrees;
    }
    return env;
}
// Native runtime: one material-bound sprite/trail layer per declared renderer
// layer, built through the same EfctLayerSnapshot/MakeSprites/MakeTrails path.
EfctRenderFrame native_render_frame(const EfctNative::Program &native, EfctNative::Frame state,
                                    std::span<const EfctMaterialBinding> materials, const EfctRenderOptions &options)
{
    if (materials.size() != native.layers.size())
        throw Error("EFCT material bindings do not cover every native layer");
    EfctPreviewLayer::Style style{options.size,
                                  {options.brightness * options.tint[0], options.brightness * options.tint[1],
                                   options.brightness * options.tint[2], options.tint[3]},
                                  {0, 0, 1, 1},
                                  0};
    EfctRenderFrame frame;
    frame.runtime = "native";
    frame.effect_time = state.effectTime;
    frame.live_particles = state.liveParticles;
    frame.snapshot.sourceRevision = options.source_revision;
    frame.snapshot.visibilityEpoch = options.visibility_epoch;
    for (std::size_t i = 0; i < native.layers.size(); ++i)
    {
        const auto kind = native_layer_kind(native, i);
        const auto &leaf = native.layers[i].spec.leaf;
        const auto &layer = state.layers[i];
        if (kind != NativeLayerKind::Particles)
        {
            // Rope/decal carrier layer: geometry comes from state.extra of the same renderer.
            std::vector<EfctPreviewGeometry::Sprite> sprites;
            const EfctNativeDraw::Source source{uint32_t(native.layers[i].instance), native.layers[i].renderer};
            const float width =
                materials[i] && materials[i].facade().texture ? float(materials[i].facade().texture->width) : 0.f;
            if (kind == NativeLayerKind::Rope)
            {
                for (const auto &rope : state.extra.ropes)
                    if (rope.source.instance == source.instance && rope.source.renderer == source.renderer)
                        append_rope(sprites, rope, width, style, options.camera_source);
            }
            else
            {
                // Persistent decal log; this carrier layer draws the decals of its material slot.
                const auto &siblings =
                    native.instances[native.layers[i].instance].rendererLayers[native.layers[i].renderer];
                const auto slot = uint32_t(std::find(siblings.begin(), siblings.end(), i) - siblings.begin());
                const auto &texture = materials[i] ? materials[i].facade().texture : nullptr;
                const float mapW = texture ? float(texture->width) : 0.f, mapH = texture ? float(texture->height) : 0.f;
                for (const auto &decal : state.extra.decals)
                    if (decal.source.instance == source.instance && decal.source.renderer == source.renderer &&
                        decal.layer == slot)
                        append_decal(sprites, decal, style, mapW, mapH);
            }
            if (sprites.empty())
                continue;
            EfctPreviewDraw::SnapshotBatch batch;
            if (materials[i])
                batch = EfctLayerSnapshot::Build(std::move(sprites), layer, leaf, materials[i].facade());
            else
            {
                auto *fallback =
                    kind == NativeLayerKind::Rope ? options.strip_texture.Get() : options.glow_texture.Get();
                if (!fallback)
                    continue;
                batch = plain_batch(std::move(sprites), fallback, false, layer.effectTime);
            }
            batch.visibilityCollectionKey = options.collection_key_base + std::uint64_t(i) + 1;
            frame.snapshot.batches.push_back(std::move(batch));
            continue;
        }
        if (!materials[i])
        {
            if (options.skip_unresolved_materials)
                continue;
            // Unresolved material (e.g. no packages loaded): placeholder soft additive glow so the
            // layer's particles stay visible. Only when the caller explicitly admits placeholders.
            if (!options.placeholder_materials)
                throw Error(materials[i].blocker.empty() ? "EFCT material has no validated resources"
                                                         : materials[i].blocker);
            const auto mode = leaf.orientation == EfctSpriteOrientation::Mode::SourceWorldXY
                                  ? leaf.orientation
                                  : EfctSpriteOrientation::Mode::ScreenAligned;
            auto sprites = EfctPreviewLayer::MakeSprites(layer, style, mode);
            if (sprites.empty())
                continue;
            auto batch = plain_batch(std::move(sprites), options.glow_texture.Get(), true, layer.effectTime);
            batch.visibilityCollectionKey = options.collection_key_base + std::uint64_t(i) + 1;
            frame.snapshot.batches.push_back(std::move(batch));
            continue;
        }
        const auto &material = materials[i].facade();
        // Native renderers decode every payload mode; modes whose material contract
        // the bound material lacks are dropped here instead of rejecting the frame.
        std::optional<EfctPreviewLayer::Config> adjusted;
        if (leaf.spriteRenderer)
        {
            const bool modernOk =
                material.modernSpriteBackend && material.modernSpriteParams && material.nativeSpritePixelProgram;
            const bool dropYaw = leaf.nativeScreenYaw && material.modernSpriteBackend && !modernOk;
            const bool modernGeometry =
                leaf.requiresModernSprite || (leaf.nativeScreenYaw && !dropYaw && material.modernSpriteBackend);
            const bool dropErosion =
                leaf.spriteRenderer->erosionEnabled && !(modernGeometry && modernOk && material.nativeSpriteErosion);
            if (dropYaw || dropErosion)
            {
                adjusted = leaf;
                if (dropYaw)
                    adjusted->nativeScreenYaw = false;
                if (dropErosion)
                {
                    adjusted->spriteRenderer->erosionEnabled = false;
                    adjusted->spriteRenderer->erosionHardness = 0;
                    adjusted->spriteRenderer->erosionByte = 0;
                }
            }
        }
        if (leaf.trailRenderer && EfctTrailGeometry::ModernParameters(leaf.trailRenderer->geometry) &&
            !(material.nativeTrailTargetAlpha && material.nativeTrailModeProgram))
        {
            if (!adjusted)
                adjusted = leaf;
            auto &g = adjusted->trailRenderer->geometry;
            g.flipU = g.flipV = g.unitLength = g.reverseDirection = false;
            g.backend = EfctTrailGeometry::Backend::NativeCpuReference;
        }
        const auto &cfg = adjusted ? *adjusted : leaf;
        if (cfg.trailRenderer)
            ValidateTrailRendererMaterial(material, *cfg.trailRenderer);
        ValidateModernSpriteMaterial(material,
                                     cfg.requiresModernSprite || (cfg.nativeScreenYaw && material.modernSpriteBackend),
                                     cfg.spriteRenderer && cfg.spriteRenderer->erosionEnabled);
        auto batch =
            cfg.trailRenderer
                ? EfctLayerSnapshot::BuildTrail(EfctPreviewLayer::MakeTrails(layer, style), layer, cfg, material)
                : EfctLayerSnapshot::Build(EfctPreviewLayer::MakeSprites(layer, style, cfg.orientation), layer, cfg,
                                           material);
        batch.visibilityCollectionKey = options.collection_key_base + std::uint64_t(i) + 1;
        frame.snapshot.batches.push_back(std::move(batch));
    }
    // Render light source: the preview has no deferred/dynamic lighting, so each
    // light is an additive glow billboard (light colour, radius) over the scene.
    if (!state.extra.lights.empty() && options.glow_texture)
    {
        std::vector<EfctPreviewGeometry::Sprite> glows;
        glows.reserve(state.extra.lights.size());
        for (const auto &light : state.extra.lights)
        {
            const float half = light.radius * style.halfExtentPerRadius;
            if (!(half > 0) || !std::isfinite(half))
                continue;
            glows.push_back({preview_axes(light.position),
                             half,
                             half,
                             0.f,
                             styled({light.color[0], light.color[1], light.color[2], .25f}, style),
                             {0, 0, 1, 1}});
        }
        if (!glows.empty())
        {
            auto batch = plain_batch(std::move(glows), options.glow_texture.Get(), true, state.effectTime);
            batch.visibilityCollectionKey = options.collection_key_base + std::uint64_t(native.layers.size()) + 1;
            frame.snapshot.batches.push_back(std::move(batch));
        }
    }
    frame.extra = std::move(state.extra);
    return frame;
}
}
static EfctNative::ControlPoint control_point(const EfctControlPoint &p)
{
    EfctNative::ControlPoint cp;
    cp.position = p.position;
    cp.forward = p.forward;
    cp.right = p.right;
    cp.up = p.up;
    return cp;
}
EfctRenderFrame make_efct_render_frame(const EfctProgram &program, std::span<const EfctMaterialBinding> materials,
                                       const EfctRenderOptions &options)
{
    if (!std::isfinite(options.time) || options.time < 0 || !std::isfinite(options.size) || options.size <= 0 ||
        !std::isfinite(options.brightness) || options.brightness < 0 || !options.visibility_epoch)
        throw Error("Invalid EFCT render clock/style/epoch");
    if (!program.native)
        throw Error("EFCT program has no native runtime");
    if (materials.size() != program.native->layers.size())
        throw Error("EFCT material bindings do not cover every native layer");
    EfctNative::EvaluateOptions evaluate;
    evaluate.env = native_environment(options);
    evaluate.velocity = options.velocity;
    if (options.other_points != std::array<float, 3>{})
        for (std::int32_t i = 1; i < std::int32_t(EfctNative::ControlPointCount); ++i)
        {
            EfctNative::ControlPoint point;
            point.position = options.other_points;
            evaluate.controlPoints.push_back({i, point});
        }
    // After the general place: a control point of the list wins.
    for (const auto &p : options.control_points)
        evaluate.controlPoints.push_back({p.index, control_point(p)});
    return native_render_frame(*program.native,
                               EfctNative::Evaluate(*program.native, options.time, options.seed, evaluate), materials,
                               options);
}
EfctCullRules efct_cull_rules(const EfctProgram &program)
{
    EfctCullRules rules;
    if (!program.native || program.native->instances.empty())
        return rules;
    const auto &h = program.native->elements[program.native->instances.front().element].info.header;
    const auto positive = [&](std::size_t offset) {
        const float v = EfctNative::Read<float>(h, offset, 0.f);
        return std::isfinite(v) && v > 0 ? v : 0.f;
    };
    rules.maximum_distance = positive(0xEC);
    rules.minimum_distance = positive(0xF0);
    rules.sleep_seconds = positive(0xF8);
    rules.distance_exempt =
        EfctNative::Read<std::uint8_t>(h, 0xFE, 0) != 0 || EfctNative::Read<std::uint8_t>(h, 0xFF, 0) != 0;
    return rules;
}
struct EfctLiveEffect::Impl
{
    std::shared_ptr<const EfctProgram> program;
    std::uint32_t seed = 0;
    std::vector<EfctControlPoint> points;
    std::unique_ptr<EfctNative::Runner> runner;
    bool moved = false;
    double pending = 0;
    std::uint64_t runs = 0;
    const EfctNative::Program &native() const { return *program->native; }
    const EfctNative::ElementDef &root() const { return native().elements[native().instances.front().element]; }
    // Equal steps no longer than the replay tick, each call with its own work ledger.
    void run(double seconds)
    {
        const auto steps = std::max<std::uint64_t>(1, std::uint64_t(std::ceil(seconds / EfctNative::Step - 1e-6)));
        const float dt = float(seconds / double(steps));
        EfctNative::WorkLedger ledger;
        ledger.maxTicks = native().workTicks;
        ledger.maxPool = native().workPool;
        runner->SetLedger(&ledger);
        try
        {
            for (std::uint64_t i = 0; i < steps; ++i)
            {
                if (moved || settling)
                {
                    // The step after a move sets the same points again: they are at rest, so their velocity is 0.
                    for (const auto &p : points)
                        runner->SetControlPoint(p.index, control_point(p), dt);
                    settling = moved;
                    moved = false;
                }
                runner->Step(dt);
            }
        }
        catch (...)
        {
            runner->SetLedger(nullptr);
            throw;
        }
        runner->SetLedger(nullptr);
    }
    bool settling = false;
    void start(const EfctRenderOptions &view)
    {
        EfctNative::EvaluateOptions options;
        options.env = native_environment(view);
        for (const auto &p : points)
            options.controlPoints.push_back({p.index, control_point(p)});
        runner = std::make_unique<EfctNative::Runner>(native(), seed, options);
        moved = settling = false;
        pending = 0;
        if (root().warmup > 0)
            run(double(root().warmup));
    }
};
EfctLiveEffect::EfctLiveEffect(std::shared_ptr<const EfctProgram> program, std::uint32_t seed,
                               std::vector<EfctControlPoint> control_points, const EfctRenderOptions &view)
    : impl_(std::make_unique<Impl>())
{
    if (!program || !program->native || program->native->instances.empty())
        throw Error("EFCT program has no native runtime");
    impl_->program = std::move(program);
    impl_->seed = seed;
    impl_->points = std::move(control_points);
    impl_->start(view);
}
EfctLiveEffect::~EfctLiveEffect() = default;
EfctLiveEffect::EfctLiveEffect(EfctLiveEffect &&) noexcept = default;
EfctLiveEffect &EfctLiveEffect::operator=(EfctLiveEffect &&) noexcept = default;
void EfctLiveEffect::set_control_points(std::vector<EfctControlPoint> control_points)
{
    if (control_points == impl_->points)
        return;
    impl_->points = std::move(control_points);
    impl_->moved = true;
}
void EfctLiveEffect::advance(double seconds, const EfctRenderOptions &view)
{
    auto &s = *impl_;
    if (!std::isfinite(seconds) || seconds <= 0)
        return;
    s.runner->SetEnvironment(native_environment(view));
    s.pending += seconds;
    if (s.pending < std::max(EfctNative::LeastStep, double(s.root().minStep))) // header 0x110 minimum step
        return;
    const double elapsed = std::exchange(s.pending, 0.);
    s.run(elapsed);
    if (s.runner->Finished())
    {
        ++s.runs;
        s.start(view);
    }
}
EfctRenderFrame EfctLiveEffect::frame(std::span<const EfctMaterialBinding> materials, const EfctRenderOptions &options)
{
    auto &s = *impl_;
    const auto &native = s.native();
    if (materials.size() != native.layers.size())
        throw Error("EFCT material bindings do not cover every native layer");
    s.runner->SetEnvironment(native_environment(options));
    auto out = native_render_frame(native, EfctNative::FinishFrame(native, s.runner->Render()), materials, options);
    // The common view measures from its control point, which a placed effect does not have at the world origin.
    for (auto &batch : out.snapshot.batches)
    {
        const auto layer = std::size_t(batch.visibilityCollectionKey - options.collection_key_base - 1);
        if (!batch.commonView || layer >= native.layers.size())
            continue;
        const auto &cps = s.runner->Systems()[native.layers[layer].instance]->ControlPoints();
        batch.origin = preview_axes(cps[std::max(0, int(batch.commonView->controlPoint))].position);
    }
    return out;
}
bool EfctLiveEffect::bounds(std::array<float, 3> &minimum, std::array<float, 3> &maximum) const
{
    bool any = false;
    for (const auto &system : impl_->runner->Systems())
    {
        const auto &particles = system->Particles();
        for (std::uint32_t i = 0; i < particles.Count(); ++i)
        {
            const auto &p = particles.V(EfctNative::XYZ, i);
            const float authored = particles.F(EfctNative::Radius, i);
            const float radius = std::isfinite(authored) ? std::abs(authored) : 0.f;
            if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
                continue;
            for (std::size_t a = 0; a < 3; ++a)
            {
                minimum[a] = any ? std::min(minimum[a], p[a] - radius) : p[a] - radius;
                maximum[a] = any ? std::max(maximum[a], p[a] + radius) : p[a] + radius;
            }
            any = true;
        }
    }
    return any;
}
std::size_t EfctLiveEffect::live_particles() const
{
    std::size_t n = 0;
    for (const auto &system : impl_->runner->Systems())
        n += system->Particles().Count();
    return n;
}
std::uint64_t EfctLiveEffect::completed_runs() const
{
    return impl_->runs;
}
bool efct_layer_material_optional(const EfctProgram &program, std::size_t layer)
{
    return program.native && layer < program.native->layers.size() &&
           native_layer_kind(*program.native, layer) != NativeLayerKind::Particles;
}
bool efct_program_draws_models(const EfctProgram &program)
{
    return program.native && (program.native->drawKinds & EfctNativeDraw::KindModel) != 0;
}
}
