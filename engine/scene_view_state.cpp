#include "scene_view_internal.hpp"
#include "engine/scene_effect_models.hpp"
#include "modules/ReBuild/map_parallel.hpp"
// Split from scene_view.cpp (build speed); see scene_view_internal.hpp.
namespace rsr::scene_detail
{
void State::ensureNative()
    {
        if (nativeStages || !nativeError.empty())
            return;
        try
        {
            ComPtr<ID3DBlob> vs, errors;
            if (FAILED(rsr::compile_shader_cached(kReSearchNativeSource, strlen(kReSearchNativeSource),
                                                  "ReSearch game shader vertices", nullptr, nullptr, "vs", "vs_5_0",
                                                  D3DCOMPILE_ENABLE_STRICTNESS, 0, &vs, &errors)))
                throw Error(
                    errors ? std::string(static_cast<const char *>(errors->GetBufferPointer()), errors->GetBufferSize())
                           : "ReSearch game shader vertex compile failed");
            const D3D11_INPUT_ELEMENT_DESC elements[] = {
                {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 2, DXGI_FORMAT_R32G32_UINT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, 0, 44, D3D11_INPUT_PER_VERTEX_DATA, 0},
                {"TEXCOORD", 6, DXGI_FORMAT_R32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1}};
            hr(device->CreateInputLayout(elements, UINT(std::size(elements)), vs->GetBufferPointer(),
                                         vs->GetBufferSize(), &nativeLayout),
               "ReSearch game shader vertex layout failed");
            const float zero = 0;
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth = 4;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
            D3D11_SUBRESOURCE_DATA data{&zero, 0, 0};
            hr(device->CreateBuffer(&desc, &data, &nativeSelected), "ReSearch game shader vertex stream failed");
            nativeStages = std::make_unique<map::NativeVertexStages>(device.Get(), kReSearchNativeSource);
            nativeEngine = std::make_unique<map::NativeEngineState>(device.Get());
        }
        catch (const std::exception &e)
        {
            nativeError = e.what();
            std::fprintf(stderr, "[retriever-game-shaders] unavailable, editor shading is used: %s\n",
                         nativeError.c_str());
            nativeStages.reset();
            nativeEngine.reset();
            nativeLayout.Reset();
        }
    }
void State::updateEnvironment()
    {
        if (environmentOwner != owner.get())
        {
            environmentOwner = owner.get();
            environments.clear();
            gameEnvironment = {};
            cachedEnvironment = UINT64_MAX;
            for (const auto &p : packages)
                for (const auto &a : p.assets)
                {
                    const auto *profile = asset_version_profile(a);
                    if (!profile)
                        continue;
                    if (a.type == "cube")
                        environments.push_back({&p, &a});
                    else if (a.type == "txtr" && profile->resource_flags_offset &&
                             (p.view().u8(a.header.offset + profile->resource_flags_offset) & kTextureResourceCubemap))
                        environments.push_back({&p, &a});
                }
        }
        EnvironmentAsset selected{};
        if (lighting.useGameEnvironment)
            for (auto item : environments)
                if (!lighting.environmentGuid || lighting.environmentGuid == item.asset->guid)
                {
                    selected = item;
                    break;
                }
        uint64_t guid = selected.asset ? selected.asset->guid : 0;
        if (guid == cachedEnvironment)
            return;
        cachedEnvironment = guid;
        gameEnvironment = {};
        environmentError.clear();
        if (!selected.asset)
            return;
        try
        {
            auto &p = *selected.package;
            auto &a = *selected.asset;
            Bytes dds;
            if (a.type == "txtr")
            {
                auto result = export_rpak_texture(p, a);
                for (auto &file : result.files)
                    if (lower(file.path).ends_with(".dds"))
                    {
                        dds = std::move(file.bytes);
                        break;
                    }
            }
            else
            {
                // Reused Alpha cube_decode.h contract (our authored extension).
                const auto v = p.view();
                auto h = a.header.offset;
                auto width = v.u16(h + 16), height = v.u16(h + 18), mips = v.u16(h + 34);
                auto stored = v.u32(h + 24), decoded = v.u32(h + 28), facePitch = v.u32(h + 40);
                if (width != height || width < 4 || width > 2048 || (width & (width - 1)) || !mips || mips > 12 ||
                    v.u16(h + 32) != 3 || !stored || decoded > 128 * 1024 * 1024)
                    throw Error("Invalid cube v3 dimensions/compression");
                uint64_t faceBytes = 0;
                unsigned maximum = 1;
                for (unsigned n = width; n > 1; n >>= 1)
                    ++maximum;
                if (mips > maximum)
                    throw Error("Cubemap has too many mips");
                for (unsigned mip = 0; mip < mips; ++mip)
                {
                    auto dim = std::max(1u, unsigned(width) >> mip);
                    faceBytes += uint64_t((dim + 3) / 4) * ((dim + 3) / 4) * 16;
                }
                if (faceBytes != facePitch || faceBytes * 6 != decoded)
                    throw Error("Cubemap BC6H layout does not match declared size");
                auto pixels = decode_oodle_payload(read_asset_stream(p, a, stored), decoded);
                dds.resize(148 + pixels.size());
                auto put = [&](unsigned at, uint32_t value) {
                    std::memcpy(dds.data() + at, &value, 4);
                };
                put(0, 0x20534444);
                put(4, 124);
                put(8, 0xa1007);
                put(12, height);
                put(16, width);
                put(20, ((width + 3) / 4) * ((height + 3) / 4) * 16);
                put(28, mips);
                put(76, 32);
                put(80, 4);
                put(84, 0x30315844);
                put(108, 0x401008);
                put(112, 0xfe00);
                put(128, 95);
                put(132, 3);
                put(136, 4);
                put(140, 1);
                std::copy(pixels.begin(), pixels.end(), dds.begin() + 148);
            }
            auto uploaded = upload_dds(device.Get(), dds);
            if (!uploaded.cube || uploaded.slices != 6)
                throw Error("Environment must contain one six-face cubemap");
            gameEnvironment = std::move(uploaded);
        }
        catch (const std::exception &e)
        {
            environmentError = e.what();
        }
    }
void State::listSequences(EffectModel &entry)
    {
        if (entry.listed)
            return;
        entry.listed = true;
        if (!entry.package || !entry.asset || !entry.model || entry.model->bones.empty())
            return;
        try
        {
            for (auto guid : model_animation_guids(packages, *entry.package, *entry.asset))
            {
                EffectSequence sequence;
                sequence.guid = guid;
                for (const auto &p : packages)
                {
                    for (const auto &a : p.assets)
                        if (a.guid == guid && a.type == "aseq")
                        {
                            sequence.package = &p;
                            sequence.asset = &a;
                            break;
                        }
                    if (sequence.asset)
                        break;
                }
                if (sequence.asset)
                    try
                    {
                        sequence.info = inspect_animation(*sequence.package, *sequence.asset);
                    }
                    catch (const std::exception &)
                    {
                    }
                entry.sequences.push_back(std::move(sequence));
            }
        }
        catch (const std::exception &)
        {
            entry.sequences.clear();
        }
    }
int State::resolveSequence(EffectModel &entry, const std::string &activity, const std::string &name)
    {
        const std::string key = (activity.empty() ? "s:" + sequenceKey(name) : "a:" + lower(activity));
        if (auto it = entry.named.find(key); it != entry.named.end())
            return it->second;
        int found = -1;
        listSequences(entry);
        if (!activity.empty())
        {
            const auto want = lower(activity);
            for (size_t i = 0; i < entry.sequences.size() && found < 0; ++i)
                if (lower(entry.sequences[i].info.activity) == want)
                    found = int(i);
        }
        else
        {
            auto want = sequenceKey(name);
            std::vector<std::uint64_t> guids{string_to_guid(want)};
            if (!want.ends_with(".rseq"))
                guids.push_back(string_to_guid(want + ".rseq"));
            for (size_t i = 0; i < entry.sequences.size() && found < 0; ++i)
            {
                const auto &q = entry.sequences[i];
                if (std::find(guids.begin(), guids.end(), q.guid) != guids.end() ||
                    (!q.info.name.empty() && sequenceKey(q.info.name) == want) ||
                    (q.asset && !q.asset->name.empty() && sequenceKey(q.asset->name) == want))
                    found = int(i);
            }
        }
        entry.named[key] = found;
        return found;
    }
const AnimationClip *State::effectClip(EffectModel &entry, int index)
    {
        if (auto it = entry.clips.find(index); it != entry.clips.end())
            return it->second.get();
        if (entry.failed.count(index) || index < 0 || size_t(index) >= entry.sequences.size() ||
            !entry.sequences[size_t(index)].asset)
            return nullptr;
        try
        {
            const auto &q = entry.sequences[size_t(index)];
            auto clip = load_animation(packages, *q.package, *q.asset, *entry.model);
            return (entry.clips[index] = std::move(clip)).get();
        }
        catch (const std::exception &)
        {
            entry.failed.insert(index);
            return nullptr;
        }
    }
const std::vector<PreviewMatrix> *State::effectPose(EffectModel &entry, const std::string &name,
                                             const EfctNativeDraw::Model &item)
    {
        if (!(item.rate > 0) || !std::isfinite(item.time) || !entry.model || entry.model->bones.empty())
            return nullptr;
        listSequences(entry);
        if (entry.sequences.empty())
            return nullptr;
        int index = item.sequence >= 0 ? item.sequence : resolveSequence(entry, item.activity, item.sequenceName);
        if (item.sequence < 0 && index < 0)
            return nullptr;
        if (index < 0 || size_t(index) >= entry.sequences.size())
            index = 0; // the engine clamps to 0
        const auto *clip = effectClip(entry, index);
        if (!clip)
            return nullptr;
        const auto &clipInfo = animation_info(*clip);
        const unsigned frames = clipInfo.frames;
        const int maxFrame = std::max(1, frames > 1 ? int(float(frames) - 1.f + .01f) : int(frames));
        const double c = double(item.time) * double(item.rate) / double(maxFrame), cycle = c - std::trunc(c);
        const long long q = std::llround(cycle * double(maxFrame) * 8.0);
        const auto key = std::make_tuple(name, index, q);
        if (auto it = effectPoses.find(key); it != effectPoses.end())
        {
            it->second.used = effectPoseFrame;
            return it->second.palette.empty() ? nullptr : &it->second.palette;
        }
        EffectPose pose;
        pose.used = effectPoseFrame;
        try
        {
            double seconds = clipInfo.fps > 0 ? double(q) / 8.0 / double(clipInfo.fps) : 0.0;
            if (clipInfo.duration > 0)
                seconds = std::min(seconds, clipInfo.duration);
            auto sampled = sample_animation(*clip, seconds, true);
            bool ok = sampled.skinning.size() == entry.model->bones.size();
            for (const auto &m : sampled.skinning)
                for (float v : m)
                    ok = ok && std::isfinite(v);
            if (ok)
                pose.palette = std::move(sampled.skinning);
        }
        catch (const std::exception &)
        {
        }
        if (effectPoses.size() >= 512)
            for (auto it = effectPoses.begin(); it != effectPoses.end();)
                it = it->second.used + 2 < effectPoseFrame ? effectPoses.erase(it) : std::next(it);
        auto &stored = (effectPoses[key] = std::move(pose));
        return stored.palette.empty() ? nullptr : &stored.palette;
    }
void State::ensureEffectTextures()
    {
        auto stale = [&](const ComPtr<ID3D11ShaderResourceView> &view) {
            if (!view)
                return true;
            ComPtr<ID3D11Device> owner_device;
            view->GetDevice(&owner_device);
            return owner_device.Get() != device.Get();
        };
        if (!device || (!stale(efctGlow) && !stale(efctStrip)))
            return;
        auto make = [&](bool radial) {
            constexpr UINT size = 64;
            std::vector<std::uint32_t> pixels(size * size);
            for (UINT y = 0; y < size; ++y)
                for (UINT x = 0; x < size; ++x)
                {
                    const float u = (float(x) + .5f) / float(size) * 2 - 1, v = (float(y) + .5f) / float(size) * 2 - 1;
                    const float a = std::clamp(1 - (radial ? std::sqrt(u * u + v * v) : std::abs(u)), 0.f, 1.f);
                    pixels[y * size + x] = 0x00ffffffu | (std::uint32_t(a * a * 255 + .5f) << 24);
                }
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = desc.Height = size;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_IMMUTABLE;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA data{pixels.data(), size * 4, 0};
            ComPtr<ID3D11Texture2D> texture;
            hr(device->CreateTexture2D(&desc, &data, &texture), "Effect glow texture creation failed");
            ComPtr<ID3D11ShaderResourceView> view;
            hr(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "Effect glow view creation failed");
            return view;
        };
        efctGlow = make(true);
        efctStrip = make(false);
    }
State::EffectModel &State::effectModel(const std::string &name)
    {
        if (auto it = effectModels.find(name); it != effectModels.end())
            return it->second;
        auto &entry = effectModels[name];
        try
        {
            std::string path = lower(name);
            std::replace(path.begin(), path.end(), '\\', '/');
            std::vector<std::string> candidates{path};
            if (path.ends_with(".mdl"))
                candidates.push_back(path.substr(0, path.size() - 4) + ".rmdl");
            for (std::size_t i = 0, n = candidates.size(); i < n; ++i)
                if (!candidates[i].starts_with("mdl/"))
                    candidates.push_back("mdl/" + candidates[i]);
            std::vector<std::uint64_t> guids;
            for (const auto &candidate : candidates)
                guids.push_back(string_to_guid(candidate));
            const Package *found = nullptr;
            const Asset *asset = nullptr;
            for (const auto &p : packages)
            {
                for (const auto &a : p.assets)
                    if (a.type == "mdl_" && asset_version_profile(a) &&
                        (std::find(guids.begin(), guids.end(), a.guid) != guids.end() ||
                         (!a.name.empty() &&
                          std::find(candidates.begin(), candidates.end(), lower(a.name)) != candidates.end())))
                    {
                        found = &p;
                        asset = &a;
                        break;
                    }
                if (asset)
                    break;
            }
            if (!asset)
                throw Error("Effect model " + name + " is not in the loaded RPak set");
            entry.package = found;
            entry.asset = asset;
            auto loaded = std::make_shared<const ModelPreview>(preview_model(*found, *asset));
            auto gpu = std::make_unique<ModelGpu>();
            gpu->initialize(device.Get(), *loaded);
            if (!modelLibrary)
                modelLibrary = std::make_unique<ModelMaterialLibrary>(packages, device.Get());
            for (const auto &material : loaded->materials)
                gpu->materials.push_back(material.guid
                                             ? modelLibrary->resolve(material.guid)
                                             : modelLibrary->resolve_vpk(material.name, loaded->material_search_paths));
            std::set<uint32_t> lods;
            for (const auto &mesh : loaded->submeshes)
                lods.insert(mesh.lod);
            entry.lod = lods.empty() ? 0 : *lods.begin();
            entry.model = std::move(loaded);
            entry.gpu = std::move(gpu);
        }
        catch (const std::exception &e)
        {
            entry.model.reset();
            entry.gpu.reset();
            entry.error = e.what();
        }
        return entry;
    }
std::vector<EfctNativeDraw::Model> State::loadedEffectModels(const std::vector<EfctNativeDraw::Model> &items)
    {
        if (!backgroundLoading)
            return items;
        if (!effectLoader)
        {
            effectLoader = std::make_shared<SceneEffectModels>(device.Get(), owner, packages);
            effectLoading = std::make_shared<std::atomic<bool>>(false);
        }
        auto missing = effectLoader->missing(items);
        if (missing.empty())
            return items;
        std::vector<EfctNativeDraw::Model> ready;
        for (const auto &item : items)
            if (effectLoader->missing({item}).empty())
                ready.push_back(item);
        if (!effectLoading->exchange(true))
            map::parallel::RangePool::get().post([loader = effectLoader, loading = effectLoading, missing = std::move(missing)] {
                try
                {
                    preview_studio::StudioCube::prepare();
                    loader->prepare(missing);
                }
                catch (const std::exception &)
                {
                    // The model stays missing and is asked for again.
                }
                loading->store(false);
            });
        return ready;
    }
size_t State::drawEffectModels(const std::vector<EfctNativeDraw::Model> &items, const XMMATRIX &viewProjection)
    {
        const XMMATRIX toPreview = SourceToPreview();
        size_t triangles = 0;
        ++effectPoseFrame;
        struct Job
        {
            size_t item;
            EffectModel *entry;
            const std::vector<PreviewMatrix> *pose;
        };
        std::vector<Job> jobs;
        jobs.reserve(items.size());
        for (size_t i = 0; i < items.size(); ++i)
        {
            auto &entry = effectModel(items[i].model);
            if (!entry.gpu || !entry.model)
                continue;
            jobs.push_back({i, &entry, effectPose(entry, items[i].model, items[i])});
        }
        // Group instances sharing a model and pose (one palette upload each). Groups keep the order of their first
        // instance, so draw order is deterministic and independent of heap addresses.
        std::map<std::pair<const EffectModel *, const void *>, size_t> groupOrder;
        for (const auto &job : jobs)
            groupOrder.try_emplace({job.entry, job.pose}, groupOrder.size());
        std::stable_sort(jobs.begin(), jobs.end(), [&](const Job &a, const Job &b) {
            return groupOrder.at({a.entry, a.pose}) < groupOrder.at({b.entry, b.pose});
        });
        const EffectModel *lastEntry = nullptr;
        const void *lastPose = nullptr;
        for (const auto &job : jobs)
        {
            const auto &item = items[job.item];
            auto &entry = *job.entry;
            if (job.entry != lastEntry || job.pose != lastPose)
            {
                entry.gpu->uploadPalette(context.Get(), job.pose ? std::span<const PreviewMatrix>(*job.pose)
                                                                 : std::span<const PreviewMatrix>());
                lastEntry = job.entry;
                lastPose = job.pose;
            }
            const auto &f = item.basis[0];
            const auto &l = item.basis[1];
            const auto &u = item.basis[2];
            const float k = item.scale;
            const XMMATRIX local(f[0] * k, f[1] * k, f[2] * k, 0, l[0] * k, l[1] * k, l[2] * k, 0, u[0] * k, u[1] * k,
                                 u[2] * k, 0, item.origin[0], item.origin[1], item.origin[2], 1);
            XMFLOAT4X4 instance;
            XMStoreFloat4x4(&instance, local * toPreview * viewProjection);
            const auto families = entry.model->skin_families.size();
            const uint32_t skin = item.skin >= 0 && std::size_t(item.skin) < families ? uint32_t(item.skin) : 0;
            std::map<uint32_t, uint32_t> itemBodies;
            if (item.body >= 0 && std::size_t(item.body) < entry.model->bodyparts.size() &&
                entry.model->bodyparts[std::size_t(item.body)].models.size() > 1)
                itemBodies[uint32_t(item.body)] = 1;
            triangles += entry.gpu->draw(context.Get(), *entry.model, instance, entry.lod, skin, itemBodies, false,
                                         &materialFrame);
        }
        for (auto &[name, entry] : effectModels)
            if (entry.gpu)
                entry.gpu->uploadPalette(context.Get(), {}); // leave shared GPU models in reference pose
        return triangles;
    }
// The overlay stands on the palette the mesh is drawn with: the rest pose stood upright, or the animated pose.
void State::updateDiagnostics()
    {
        diagnostics.bones.clear();
        if (!model)
            return;
        const auto convert = [](const PreviewMatrix &m) {
            const unsigned p[3]{0, 1, 2};
            XMFLOAT4X4 v{};
            v._44 = 1;
            for (unsigned row = 0; row < 3; ++row)
            {
                for (unsigned col = 0; col < 3; ++col)
                    v.m[col][row] = m[p[row] * 4 + p[col]];
                v.m[3][row] = m[p[row] * 4 + 3];
            }
            return XMLoadFloat4x4(&v);
        };
        std::vector<XMMATRIX> world;
        world.reserve(model->bones.size());
        for (size_t i = 0; i < model->bones.size(); ++i)
        {
            const auto &bone = model->bones[i];
            auto m = convert(bone.world);
            if (i < modelPalette.size())
                m = m * convert(modelPalette[i]);
            world.push_back(m);
        }
        for (size_t i = 0; i < world.size(); ++i)
        {
            const auto &bone = model->bones[i];
            auto local = world[i];
            if (bone.parent >= 0 && size_t(bone.parent) < world.size())
                local = local * XMMatrixInverse(nullptr, world[bone.parent]);
            XMVECTOR scale, rotation, translation;
            if (!XMMatrixDecompose(&scale, &rotation, &translation, local))
                throw Error("Attachment overlay cannot decompose the posed bone transform");
            XMFLOAT3 p, k;
            XMFLOAT4 q;
            XMStoreFloat3(&p, translation);
            XMStoreFloat3(&k, scale);
            XMStoreFloat4(&q, rotation);
            alpha::DXBone_t b;
            b.name = bone.name.c_str();
            b.parent = bone.parent;
            b.pos = {p.x, p.y, p.z};
            b.scale = {k.x, k.y, k.z};
            b.quat = {q.x, q.y, q.z, q.w};
            diagnostics.bones.push_back(b);
        }
        if (diagnostics.attachments.size() != model->attachments.size())
        {
            diagnostics.attachments.clear();
            for (const auto &a : model->attachments)
            {
                alpha::DXAttachment_t item;
                item.name = a.name;
                item.bone = int(a.bone);
                item.flags = a.flags;
                XMFLOAT4X4 v;
                XMStoreFloat4x4(&v, convert(a.local));
                for (unsigned row = 0; row < 3; ++row)
                {
                    for (unsigned col = 0; col < 3; ++col)
                        item.local[row * 4 + col] = v.m[col][row];
                    item.local[row * 4 + 3] = v.m[3][row];
                }
                diagnostics.attachments.push_back(std::move(item));
            }
        }
    }
void State::refreshAdsMotion()
    {
        if (!model)
            return;
        if (!adsClip)
        {
            viewmodel.adsMotion.seconds = float(viewmodel.duration);
            viewmodel.adsMotion.source = "Animation endpoints: no clip supplied";
            return;
        }
        if (adsMotionClip == adsClip.get() && adsMotionTolerance == viewmodel.adsMotionTolerance &&
            adsMotionBone == viewmodel.adsMotionBone)
            return;
        viewmodel.adsMotion =
            adsSampler
                ? alpha::EstimateAdsMotion(*model, adsSampleInfo, adsSampler, viewmodel.adsMotionBone,
                                           viewmodel.adsMotionTolerance)
                : alpha::EstimateAdsMotion(*model, *adsClip, viewmodel.adsMotionBone, viewmodel.adsMotionTolerance);
        adsMotionClip = adsClip.get();
        adsMotionTolerance = viewmodel.adsMotionTolerance;
        adsMotionBone = viewmodel.adsMotionBone;
    }
void State::controls()
    {
        if (options.offscreen)
        {
            toolbarHeight = 0;
            return;
        }
        const auto button = [&](const wchar_t *text, int id, DWORD style = BS_PUSHBUTTON) {
            auto child =
                CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, 0, 0, 1, 1, window,
                                reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            if (!child)
                throw Error("Cannot create scene transport control");
            SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
            return child;
        };
        play = button(L"Play", Play);
        restart = button(L"Restart", Restart);
        loop = button(L"Loop", Loop, BS_AUTOCHECKBOX);
        cameraButton = button(L"Orbit", Camera);
        resetCamera = button(L"Reset camera", ResetCamera);
        bloom = button(L"Bloom", Bloom, BS_AUTOCHECKBOX);
        SendMessageW(loop, BM_SETCHECK, BST_CHECKED, 0);
        SendMessageW(bloom, BM_SETCHECK, BST_CHECKED, 0);
        seek = CreateWindowExW(0, TRACKBAR_CLASSW, L"Timeline",
                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS, 0, 0, 1, 1, window,
                               reinterpret_cast<HMENU>(INT_PTR(Seek)), GetModuleHandleW(nullptr), nullptr);
        lodControl = CreateWindowExW(0, L"COMBOBOX", L"LOD", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 0, 1, 1,
                                     window, reinterpret_cast<HMENU>(INT_PTR(Lod)), GetModuleHandleW(nullptr), nullptr);
        skinControl =
            CreateWindowExW(0, L"COMBOBOX", L"Skin", WS_CHILD | WS_TABSTOP | CBS_DROPDOWNLIST, 0, 0, 1, 1, window,
                            reinterpret_cast<HMENU>(INT_PTR(Skin)), GetModuleHandleW(nullptr), nullptr);
        bonesControl = button(L"Bones", Bones, BS_AUTOCHECKBOX);
        ShowWindow(bonesControl, SW_HIDE);
        if (!seek || !lodControl || !skinControl)
            throw Error("Cannot create scene timeline/model controls");
        SendMessageW(seek, TBM_SETRANGE, TRUE, MAKELPARAM(0, 10000));
        SetTimer(window, 1, 16, nullptr);
        layout();
    }
void State::layout()
    {
        if (options.offscreen)
        {
            toolbarHeight = 0;
            return;
        }
        RECT r{};
        GetClientRect(window, &r);
        std::vector<HWND> controls{play, restart, loop, cameraButton, resetCamera, bloom};
        std::vector<int> widths{56, 60, 52, 76, 96, 64};
        if (model)
        {
            controls.insert(controls.end(), {lodControl, skinControl, bonesControl});
            widths.insert(widths.end(), {72, 72, 64});
        }
        int x = 4, rows = 1;
        for (int width : widths)
        {
            if (x > 4 && x + width > r.right)
            {
                ++rows;
                x = 4;
            }
            x += width + 4;
        }
        toolbarHeight = rows * 28 + 34;
        const int y = std::max(0, int(r.bottom) - toolbarHeight);
        x = 4;
        int row = 0;
        for (size_t i = 0; i < controls.size(); ++i)
        {
            if (x > 4 && x + widths[i] > r.right)
            {
                ++row;
                x = 4;
            }
            MoveWindow(controls[i], x, y + row * 28 + 3, widths[i],
                       controls[i] == lodControl || controls[i] == skinControl ? 240 : 24, TRUE);
            x += widths[i] + 4;
        }
        MoveWindow(seek, 4, y + rows * 28 + 2, std::max(1, int(r.right) - 8), 28, TRUE);
    }
void State::initialize()
    {
        if (device)
            return;
        if (options.offscreen)
        {
            if (!options.shared_device || !options.shared_context)
                throw Error("Offscreen scene requires a shared D3D11 device/context");
            ComPtr<ID3D11Device> contextDevice;
            options.shared_context->GetDevice(&contextDevice);
            if (contextDevice.Get() != options.shared_device)
                throw Error("Offscreen scene device/context mismatch");
            device = options.shared_device;
            context = options.shared_context;
            ComPtr<IDXGIDevice> dxgi;
            ComPtr<IDXGIAdapter> adapter;
            DXGI_ADAPTER_DESC desc{};
            if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter)) &&
                SUCCEEDED(adapter->GetDesc(&desc)))
                status.warp = desc.VendorId == 0x1414 && desc.DeviceId == 0x8c;
            device.As(&debug);
            status.debug_available = bool(debug);
            resize();
            return;
        }
        RECT r{};
        GetClientRect(window, &r);
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = std::max<LONG>(1, r.right);
        desc.BufferDesc.Height = std::max<LONG>(1, r.bottom);
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 1;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        const D3D_FEATURE_LEVEL requested = D3D_FEATURE_LEVEL_11_0;
        D3D_FEATURE_LEVEL obtained{};
        const auto create = [&](D3D_DRIVER_TYPE type, UINT flags) {
            device.Reset();
            context.Reset();
            swap.Reset();
            return D3D11CreateDeviceAndSwapChain(nullptr, type, nullptr, flags, &requested, 1, D3D11_SDK_VERSION, &desc,
                                                 &swap, &device, &obtained, &context);
        };
        const auto createType = [&](D3D_DRIVER_TYPE type) {
            HRESULT result = create(type, options.debug_device ? D3D11_CREATE_DEVICE_DEBUG : 0);
            if (result == DXGI_ERROR_SDK_COMPONENT_MISSING && options.debug_device)
                result = create(type, 0);
            return result;
        };
        HRESULT result = createType(D3D_DRIVER_TYPE_HARDWARE);
        status.warp = false;
        hr(result, "Scene GPU device creation failed");
        device.As(&debug);
        status.debug_available = bool(debug);
        if (debug)
            debug->SetMessageCountLimit(1024);
        resize();
    }
void State::resize()
    {
        if (!device)
            return;
        if (options.offscreen)
        {
            if (back && target && canvas && status.width == canvasWidth && status.height == canvasHeight)
                return;
            context->OMSetRenderTargets(0, nullptr, nullptr);
            ID3D11ShaderResourceView *empty[8]{};
            context->PSSetShaderResources(0, 8, empty);
            canvas.Reset();
            target.Reset();
            back.Reset();
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = canvasWidth;
            desc.Height = canvasHeight;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_R8G8B8A8_TYPELESS;
            desc.SampleDesc.Count = 1;
            desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
            hr(device->CreateTexture2D(&desc, nullptr, &back), "Scene canvas allocation failed");
            D3D11_RENDER_TARGET_VIEW_DESC view{};
            view.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
            hr(device->CreateRenderTargetView(back.Get(), &view, &target), "Scene canvas display target failed");
            D3D11_SHADER_RESOURCE_VIEW_DESC image{};
            image.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            image.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            image.Texture2D.MipLevels = 1;
            hr(device->CreateShaderResourceView(back.Get(), &image, &canvas), "Scene canvas image view failed");
            status.width = canvasWidth;
            status.height = canvasHeight;
            epoch();
            return;
        }
        RECT r{};
        GetClientRect(window, &r);
        if (r.right < 1 || r.bottom <= toolbarHeight)
        {
            status.width = status.height = 0;
            return;
        }
        context->ClearState();
        target.Reset();
        back.Reset();
        hr(swap->ResizeBuffers(0, UINT(r.right), UINT(r.bottom), DXGI_FORMAT_UNKNOWN, 0), "Scene swap resize failed");
        hr(swap->GetBuffer(0, IID_PPV_ARGS(&back)), "Scene backbuffer unavailable");
        D3D11_RENDER_TARGET_VIEW_DESC view{};
        view.Format = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
        view.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        hr(device->CreateRenderTargetView(back.Get(), &view, &target), "Scene display transfer target failed");
        status.width = UINT(r.right);
        status.height = UINT(r.bottom - toolbarHeight);
        epoch();
    }
void State::release()
    {
        forgetEffectModels();
        diagnostics = {};
        program.reset();
        bindings.clear();
        model.reset();
        modelGpu.reset();
        restPalette.clear();
        modelPalette.clear();
        companion.reset();
        companionGpu.reset();
        actors.clear();
        bodies.clear();
        library.reset();
        modelLibrary.reset();
        actorLibrary.reset();
        actorPackages.reset();
        packages = {};
        owner.reset();
        renderer.Reset();
        info = {};
        center = {};
        status.model = false;
        status.model_vertices = status.model_triangles = status.model_bones = 0;
        status.ready = false;
        status.playing = false;
        status.live_particles = status.geometry_candidates = status.material_layers = 0;
    }
void State::fail(std::string reason)
    {
        forgetEffectModels();
        diagnostics = {};
        program.reset();
        bindings.clear();
        model.reset();
        modelGpu.reset();
        restPalette.clear();
        modelPalette.clear();
        companion.reset();
        companionGpu.reset();
        actors.clear();
        status.model = false;
        renderer.Reset();
        status.ready = false;
        status.playing = false;
        status.live_particles = status.geometry_candidates = 0;
        status.blocker = std::move(reason);
        captions();
        InvalidateRect(window, nullptr, FALSE);
    }
void State::fitBounds(const std::array<float, 3> &low, const std::array<float, 3> &high, float minimumDistance)
    {
        float radiusSquared = 0;
        for (unsigned axis = 0; axis < 3; ++axis)
        {
            const float half = (high[axis] - low[axis]) * .5f;
            radiusSquared += half * half;
        }
        const float aspect = float(std::max(1u, status.width)) / float(std::max(1u, status.height));
        const float halfFov = std::atan(std::tan(XM_PI / 6) * std::min(1.f, aspect));
        const float radius = std::sqrt(radiusSquared);
        const float distance = std::max({1.f, radius * 1.12f / std::sin(halfFov), minimumDistance + radius});
        if (!std::isfinite(distance))
            return;
        for (unsigned axis = 0; axis < 3; ++axis)
            center[axis] = (low[axis] + high[axis]) * .5f;
        info.fit_distance = distance;
    }
void State::frameActors()
    {
        std::array<float, 3> low{}, high{};
        bool found = false;
        const XMMATRIX toPreview = SourceToPreview();
        for (const auto &actor : actors)
        {
            if (!actor.visible)
                continue;
            for (const auto &vertex : actor.model->vertices)
            {
                const auto &p = vertex.position;
                std::array<float, 3> posed{};
                float total = 0;
                auto add = [&](const PreviewMatrix &m, float weight) {
                    for (unsigned row = 0; row < 3; ++row)
                        posed[row] += weight * (m[row * 4] * p[0] + m[row * 4 + 1] * p[1] + m[row * 4 + 2] * p[2] +
                                                m[row * 4 + 3]);
                    total += weight;
                };
                for (const auto &influence : vertex.influences)
                    if (influence.bone < actor.palette.size())
                        add(actor.palette[influence.bone], influence.weight);
                if (total == 0)
                    add(actor.world, 1);
                XMFLOAT3 q;
                XMStoreFloat3(&q, XMVector3TransformCoord(XMVectorSet(posed[0], posed[1], posed[2], 1), toPreview));
                const float v[3]{q.x, q.y, q.z};
                for (unsigned axis = 0; axis < 3; ++axis)
                {
                    low[axis] = found ? std::min(low[axis], v[axis]) : v[axis];
                    high[axis] = found ? std::max(high[axis], v[axis]) : v[axis];
                }
                found = true;
            }
        }
        if (!found)
            return;
        fitBounds(low, high, 0);
        cameraReset();
    }
static EfctRenderOptions framing_options()
    {
        EfctRenderOptions options;
        options.placeholder_materials = true;
        return options;
    }
// The box the playback fills at these times, without the outermost twentieth on each side.
static SceneEffectFraming effect_framing(const EfctProgram &program, std::span<const EfctMaterialBinding> bindings,
                                         const std::vector<double> &times, double window, EfctRenderOptions options,
                                         const std::array<float, 3> &eye)
    {
        std::array<float, 3> low{}, high{};
        bool found = false;
        float minimumDistance = 0;
        std::vector<std::array<float, 4>> points;
        auto include = [&](const std::array<float, 3> &point, float radius) {
            if (!std::isfinite(radius) || radius < 0)
                return;
            for (float value : point)
                if (!std::isfinite(value))
                    return;
            points.push_back({point[0], point[1], point[2], radius});
            found = true;
        };

        for (double time : times)
        {
            if (time > window)
                break;
            try
            {
                options.time = time;
                auto frame = make_efct_render_frame(program, bindings, options);
                for (const auto &batch : frame.snapshot.batches)
                {
                    if (batch.suppressDraw || batch.synthetic2D)
                        continue;
                    for (const auto &sprite : batch.sprites)
                    {
                        if (sprite.rgba[3] <= .001f)
                            continue;
                        const float extent = std::hypot(sprite.halfWidth, sprite.halfHeight);
                        if (extent <= 0)
                            continue;
                        include(sprite.center, extent);
                        minimumDistance = std::max(minimumDistance, sprite.minimumCameraDistance);
                    }
                    if (!batch.trails.empty())
                    {
                        const auto geometry = EfctTrailGeometry::Build(batch.trails, batch.trailConfig, eye);
                        for (const auto &vertex : geometry.vertices)
                            if (vertex.rgba[3] > .001f)
                            {
                                include(vertex.position, 0);
                            }
                    }
                }
            }
            catch (const std::exception &)
            { /* A failed optional framing sample must not reject the selected effect. */
            }
        }
        if (!found)
            return {};
        {
            const size_t n = points.size();
            const size_t cut = n >= 20 ? n / 20 : 0;
            std::vector<float> lo(n), hi(n);
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                for (size_t i = 0; i < n; ++i)
                {
                    lo[i] = points[i][axis] - points[i][3];
                    hi[i] = points[i][axis] + points[i][3];
                }
                std::nth_element(lo.begin(), lo.begin() + cut, lo.end());
                std::nth_element(hi.begin(), hi.begin() + (n - 1 - cut), hi.end());
                low[axis] = lo[cut];
                high[axis] = hi[n - 1 - cut];
            }
        }
        return {true, low, high, minimumDistance};
    }
void State::fitEffect(const SceneEffectFraming *known)
    {
        if (!program || !status.ready)
            return;
        SceneEffectFraming framing;
        if (known)
            framing = *known;
        else
        {
            auto options = framing_options();
            options.seed = seed;
            options.size = sizeScale;
            options.lighting = particleLighting;
            options.source_revision = status.source_guid;
            options.visibility_epoch = status.visibility_epoch;
            framing = effect_framing(*program, bindings,
                                     status.time > 0 ? std::vector<double>{status.time} : efct_sample_times(*program),
                                     status.window, options, status.eye);
        }
        if (framing.found)
            fitBounds(framing.low, framing.high, framing.minimum_distance);
    }
bool State::frameThreeQuarter()
    {
        std::vector<std::array<double, 3>> points;
        thumbnail_view::Footprint footprint;
        std::array<double, 3> low{}, high{};
        points.reserve(model->vertices.size());
        // Frame only what is drawn: the shown LOD and body choices. Hidden meshes would shrink the model on screen.
        std::vector<bool> drawn(model->vertices.size(), model->submeshes.empty());
        std::uint32_t shownLod = std::numeric_limits<std::uint32_t>::max();
        for (const auto &mesh : model->submeshes)
            shownLod = std::min(shownLod, mesh.lod);
        for (const auto &mesh : model->submeshes)
        {
            const auto selected = bodies.find(mesh.bodypart);
            if (mesh.lod != shownLod || mesh.bodymodel != (selected == bodies.end() ? 0 : selected->second))
                continue;
            for (std::size_t i = mesh.first_index; i < std::size_t(mesh.first_index) + mesh.index_count; ++i)
                if (i < model->indices.size() && model->indices[i] < drawn.size())
                    drawn[model->indices[i]] = true;
        }
        for (std::size_t index = 0; index < model->vertices.size(); ++index)
        {
            if (!drawn[index])
                continue;
            const auto &vertex = model->vertices[index];
            const auto &p = vertex.position;
            std::array<double, 3> q{};
            double total = 0;
            for (const auto &influence : vertex.influences)
                if (influence.bone < modelPalette.size())
                {
                    const auto &m = modelPalette[influence.bone];
                    for (unsigned row = 0; row < 3; ++row)
                        q[row] += influence.weight * (m[row * 4] * p[0] + m[row * 4 + 1] * p[1] +
                                                      m[row * 4 + 2] * p[2] + m[row * 4 + 3]);
                    total += influence.weight;
                }
            if (total == 0)
                q = {p[0], p[1], p[2]};
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                low[axis] = points.empty() ? q[axis] : std::min(low[axis], q[axis]);
                high[axis] = points.empty() ? q[axis] : std::max(high[axis], q[axis]);
            }
            footprint.add(q[0], q[1]);
            points.push_back(q);
        }
        if (points.empty())
            return false;
        const std::array<double, 3> middle{(low[0] + high[0]) * .5, (low[1] + high[1]) * .5, (low[2] + high[2]) * .5};
        const auto view = thumbnail_view::basis(footprint);
        const double aspect = double(std::max(1u, status.width)) / double(std::max(1u, status.height));
        const double focal = 1 / std::tan(double(XM_PI) / 6);
        const auto fit = thumbnail_view::fit_centred(view, focal / aspect, focal, .85, [&](auto visit) {
            for (const auto &q : points)
                visit(q[0] - middle[0], q[1] - middle[1], q[2] - middle[2]);
        });
        if (!fit.valid)
            return false;
        XMFLOAT3 look, forward;
        XMStoreFloat3(&look, XMVector3TransformCoord(XMVectorSet(float(middle[0] + fit.shift[0]),
                                                                 float(middle[1] + fit.shift[1]),
                                                                 float(middle[2] + fit.shift[2]), 1),
                                                     SourceToPreview()));
        XMStoreFloat3(&forward,
                      XMVector3TransformNormal(XMVectorSet(float(view.forward[0]), float(view.forward[1]),
                                                           float(view.forward[2]), 0),
                                               SourceToPreview()));
        const float distance = float(fit.distance) / capture_zoom();
        center = {look.x, look.y, look.z};
        free.Reset(distance);
        orbitDistance = info.fit_distance = distance;
        free.yaw = std::atan2(forward.x, forward.z);
        free.pitch = std::asin(std::clamp(forward.y, -1.f, 1.f));
        const auto f = free.Forward();
        for (size_t i = 0; i < 3; ++i)
            free.position[i] = -f[i] * distance; // cameraReset adds center
        return true;
    }
// Where the camera stands when an effect opens, before the effect's own bounds are known.
static void effect_camera(PreviewFreeRoam &free, const EfctProgramInfo &info, float distance)
    {
        const float elevation = info.has_plane ? .785398163f : .523598776f;
        constexpr float azimuth = .610865238f;
        free.pitch = -elevation;
        free.yaw = 3.141592654f + azimuth;
        const auto f = free.Forward();
        for (size_t i = 0; i < 3; ++i)
            free.position[i] = -f[i] * distance;
    }
static float opening_distance(const EfctProgramInfo &info)
    {
        return (info.fit_distance > 0 ? info.fit_distance : 25) / capture_zoom();
    }
void State::cameraReset()
    {
        poseRoll = 0;
        poseFov = 0;
        const float distance = opening_distance(info);
        free.Reset(distance);
        orbitDistance = distance;
        if (model && threeQuarter && frameThreeQuarter())
        {
            viewmodel.firstPerson = false;
        }
        else if (model)
        {
            viewmodel.firstPerson =
                false; /* Frame the studio front: the Source forward axis (+X) points at the camera. */
            XMFLOAT3 front;
            XMStoreFloat3(&front, XMVector3TransformNormal(XMVectorSet(1, 0, 0, 0), SourceToPreview()));
            free.yaw = std::atan2(-front.x, -front.z);
            free.pitch = 0;
            free.position = {front.x * distance, front.y * distance, front.z * distance};
        }
        else
        {
            effect_camera(free, info, distance);
        }
        for (size_t i = 0; i < 3; ++i)
            free.position[i] += center[i];
        epoch();
        updateEye();
    }
void State::cameraMode(SceneCameraMode mode)
    {
        if (mode != SceneCameraMode::free_roam && mode != SceneCameraMode::orbit)
            throw Error("Invalid scene camera mode");
        updateEye();
        if (mode == SceneCameraMode::free_roam)
            free.position = status.eye;
        else
        {
            const std::array<float, 3> p{status.eye[0] - center[0], status.eye[1] - center[1],
                                         status.eye[2] - center[2]};
            orbitDistance = std::clamp(std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]), .1f,
                                       (std::numeric_limits<float>::max)());
            free.yaw = std::atan2(-p[0], -p[2]);
            free.pitch = std::clamp(std::asin(std::clamp(-p[1] / orbitDistance, -1.f, 1.f)), -1.553343f, 1.553343f);
        }
        status.camera = mode;
        if (mode == SceneCameraMode::free_roam)
            viewmodel.firstPerson = false;
        epoch();
        updateEye();
        captions();
        InvalidateRect(window, nullptr, FALSE);
    }
void State::cameraPose(const std::array<float, 3> &origin, const std::array<float, 3> &angles, float fov)
    {
        for (float v : origin)
            if (!std::isfinite(v))
                throw Error("Scene camera origin is not finite");
        for (float v : angles)
            if (!std::isfinite(v))
                throw Error("Scene camera angles are not finite");
        if (!std::isfinite(fov) || fov < 0 || fov >= 180)
            throw Error("Scene camera FOV is outside 0-180 degrees");
        const float pitch = XMConvertToRadians(angles[0]), yaw = XMConvertToRadians(angles[1]),
                    roll = XMConvertToRadians(angles[2]);
        XMFLOAT3 eye, forward;
        const float sp = std::sin(pitch), cp = std::cos(pitch), sy = std::sin(yaw), cy = std::cos(yaw),
                    sr = std::sin(roll), cr = std::cos(roll);
        XMStoreFloat3(&eye,
                      XMVector3TransformCoord(XMVectorSet(origin[0], origin[1], origin[2], 1), SourceToPreview()));
        const XMVECTOR f =
            XMVector3Normalize(XMVector3TransformNormal(XMVectorSet(cp * cy, cp * sy, -sp, 0), SourceToPreview()));
        XMStoreFloat3(&forward, f);
        const XMVECTOR sourceUp = XMVector3Normalize(XMVector3TransformNormal(
            XMVectorSet(cr * sp * cy + sr * sy, cr * sp * sy - sr * cy, cr * cp, 0), SourceToPreview()));
        const XMVECTOR level = XMVector3Cross(f, XMVector3Normalize(XMVector3Cross(XMVectorSet(0, 1, 0, 0), f)));
        poseRoll = std::atan2(XMVectorGetX(XMVector3Dot(sourceUp, XMVector3Cross(f, level))),
                              XMVectorGetX(XMVector3Dot(sourceUp, level)));
        if (!std::isfinite(poseRoll))
            poseRoll = 0;
        poseFov = fov > 0 ? 2 * std::atan(std::tan(XMConvertToRadians(fov) * .5f) * .75f) : 0;
        free.pitch = std::asin(std::clamp(forward.y, -1.f, 1.f));
        free.yaw = std::atan2(forward.x, forward.z);
        free.position = {eye.x, eye.y, eye.z};
        status.camera = SceneCameraMode::free_roam;
        viewmodel.firstPerson = false;
        epoch();
        updateEye();
        captions();
        InvalidateRect(window, nullptr, FALSE);
    }
}
namespace rsr
{
double effect_window(const EfctProgramInfo &info)
{
    return info.indefinite ? std::min(10., double(info.window_limit))
                           : std::min(info.duration, double(info.window_limit));
}
std::shared_ptr<const SceneEffectPreparation> prepare_scene_effect(
    ID3D11Device *device, std::shared_ptr<const EfctProgram> program, std::shared_ptr<const void> owner,
    std::span<const Package> packages, bool framing, const std::shared_ptr<const SceneEffectPreparation> &previous)
{
    if (!device || !program || !owner)
        throw Error("Preparing an effect needs a device, a program and the owner of its packages");
    EfctPreviewDraw::Renderer::PrepareShaders();
    auto out = std::make_shared<SceneEffectPreparation>();
    out->owner = std::move(owner);
    out->packages = packages;
    out->device = device;
    out->program = program;
    if (previous && previous->device == device && previous->packages.data() == packages.data() &&
        previous->packages.size() == packages.size())
        out->library = previous->library;
    else
        out->library = std::make_shared<EfctMaterialLibrary>(packages, device);
    const auto info = efct_program_info(*program);
    std::vector<EfctMaterialBinding> bindings;
    for (const auto &layer : info.layers)
        bindings.push_back(
            out->library->resolve(layer.material, layer.trail ? EfctMaterialKind::Trail : EfctMaterialKind::Sprite));
    if (framing)
    {
        scene_detail::PreviewFreeRoam camera;
        const float distance = scene_detail::opening_distance(info);
        camera.Reset(distance);
        scene_detail::effect_camera(camera, info, distance);
        out->framing = scene_detail::effect_framing(*program, bindings, efct_sample_times(*program),
                                                    effect_window(info), scene_detail::framing_options(),
                                                    camera.position);
    }
    return out;
}
}
