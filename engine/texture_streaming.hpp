#pragma once
// Model material textures can start full or with a small mip chain
// and change residency on workers by re-reading the pak.
// RSR_TEXTURE_STREAMING=0 restores the old behaviour (full upload, no streaming); =1 forces streaming;
// default "auto":
// admit full uploads against live local VRAM less max(512 MiB, 10%) and outstanding work.
// RSR_TEXTURE_BUDGET_MB caps bytes held by upgraded (above-base) mips; default uses remaining local GPU
// memory after reservations.
#include <cstdint>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
#include <wrl/client.h>
namespace rsr
{
struct ModelMaterialBinding;
struct GpuTexture;
}
namespace rsr::tex_stream
{
bool enabled();
// enabled and at least one streamable slot exists (auto "full" slots included: demand protects them from
// VRAM-pressure demotion)
bool active();
// Demand. key = stream handle of one texture: obtain with key_of(gpuTexture) or, for whole materials,
// use request_binding(binding, wanted_dim) which requests every streamed texture the binding samples
// (albedo/normal/emissive/gloss/layer textures and native-shader textures).
// Any still-alive ID3D11ShaderResourceView* returned for a streamed texture (e.g. binding.texture_view(role)) is
// also accepted as key (keys of released views are dropped so a reused address never resolves to a stale slot).
// Unknown keys are ignored. wanted_dim = largest wanted mip size in texels along the texture's longer axis
// (max(width,height))
// (UINT32_MAX / 0xFFFFFFFF = full resolution). Requests are max-combined per frame.
void request(const void *key, std::uint32_t wanted_dim);
void request_binding(const ModelMaterialBinding &binding, std::uint32_t wanted_dim);
const void *key_of(const GpuTexture &texture); // nullptr if not streamed
// Until the first request()/request_binding() call arrives, any texture bound for drawing counts as
// wanted at full resolution (safe fallback: visible == full).
// Owning reference safe to use off the UI thread: for a streamed view returns its slot's current view
// (taken under the slot lock), otherwise v itself AddRef'd.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> hold_view(ID3D11ShaderResourceView *v);
// Owning reference to a texture's current view, read under its slot lock: never touches a possibly
// released raw pointer.
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> hold_texture(const GpuTexture &t);
void frame_tick(); // once per frame on the UI thread: applies finished upgrades (SRV swap), ages/evicts
bool settled();    // no pending/in-flight upgrades for current requests
// Idempotent snapshot prefetch. Poll returns null until full resolution is available.
// Request again after a failed read (backoff applies). Neither call reads the pak.
void request_full_view(const GpuTexture &texture);
Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> poll_full_view(const GpuTexture &texture);
// resident_bytes: every texture allocation the streamer holds (current views, streamed bases, ready/retired
// views, pinned full views); full_bytes: full-resolution footprint of the streamed set (not a budget).
// vram_use/vram_budget: adapter local-segment DXGI usage/budget, sampled about once per second (0 = unknown).
struct Stats
{
    std::uint64_t resident_bytes, full_bytes;
    std::uint32_t pending, in_flight;
    std::uint64_t vram_use = 0, vram_budget = 0;
    std::uint32_t demoted = 0, below = 0;
}; // below: textures demanded this frame whose resident mip is under the demanded size
Stats stats();
void hibernate(bool suspend); // parks the upload workers on their condition variable (ReBuild hibernation gate)
unsigned busy_workers();      // worker threads not parked
}
