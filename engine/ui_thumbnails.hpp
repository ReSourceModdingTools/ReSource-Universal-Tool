#pragma once
// S4: shared thumbnail cache (ui3 plan S4, design 6 "Thumbnails").
// Decoding runs on a small worker pool (sized from the core count) and reuses the existing preview decoders:
// DDS through upload_dds plus a GPU resolve pass, VTF through vtf_preview_dds, every WIC-decodable image through WIC,
// and caller-supplied renderers (model, material ball, sequence pose, waveform) through ThumbSource::render.
// GPU residency is an LRU of slices in shared Texture2DArray pages, sized from detected VRAM; CPU staging is
// sized from detected RAM; uploads are budgeted per frame. Thumbnails never touch preview textures or quality.
#include "engine/ui_kit.hpp"
#include <imgui.h>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>
struct ID3D11Device;
struct ID3D11DeviceContext;
namespace rsr::ui
{

// RGBA8, display encoded (sRGB curve already applied for sRGB sources), row-major, no padding.
struct RgbaImage
{
    unsigned width = 0, height = 0;
    std::vector<std::uint8_t> rgba;
};

// Where a thumbnail or inspected texture comes from. Set exactly one producer.
struct ThumbSource
{
    // DDS bytes (legacy or DX10 header, any format the preview supports).
    std::shared_ptr<const std::vector<std::uint8_t>> dds;
    // .dds, .vtf, or any image a WIC decoder reports (thumbnail_file_extensions).
    std::filesystem::path file;
    std::shared_ptr<const RgbaImage> rgba; // already decoded pixels (Atlas frames, generated images)
    std::function<RgbaImage(unsigned max_side)> render; // custom renderer; runs on a worker thread, must be thread safe
    std::string label; // optional source label for the inspector (package/asset or path)
    bool empty() const { return !dds && file.empty() && !rgba && !render; }
};

using ThumbKey = std::uint64_t;
// Stable key from an identity string (asset GUID, package path plus asset name, file path) and a revision
// (bump it when the content changes: file write time, patch revision). 0 is never returned.
ThumbKey thumb_key(std::string_view identity, std::uint64_t revision = 0);
ThumbKey thumb_key_file(const std::filesystem::path &file); // path plus last write time
// Image files a file ThumbSource can decode: DDS, VTF and every extension the installed WIC decoders report
// (lower case, with the dot). Enumerated once per process.
const std::vector<std::string> &thumbnail_file_extensions();
bool thumbnail_file_supported(const std::filesystem::path &file);

// 128 px (rows, cards) and 256 px (big cards, LOD strips).
enum class ThumbSize : std::uint8_t
{
    Small = 0,
    Large = 1
};
// Rendered edge in pixels.
constexpr unsigned thumb_side(ThumbSize s)
{
    return s == ThumbSize::Small ? 128u : 256u;
}

struct ThumbResult
{
    ImTextureRef texture{}; // valid when ready; square, image aspect-fitted and centred on transparent
    bool ready = false, pending = false, failed = false;
    unsigned width = 0, height = 0; // source size when known
};

// Fetch only: never queues work. Marks the entry as visible this frame and may upload it (per-frame budget).
ThumbResult thumbnail_cached(ThumbKey key, ThumbSize size = ThumbSize::Small);
// Fetch, or queue a decode with this source. Call only for visible items (inside ImGuiListClipper ranges).
ThumbResult thumbnail_request(ThumbKey key, ThumbSource source, ThumbSize size = ThumbSize::Small);
// Preferred form: make() builds the source only on a miss, so steady state does no allocation.
template <class Make> ThumbResult thumbnail(ThumbKey key, Make &&make, ThumbSize size = ThumbSize::Small)
{
    auto r = thumbnail_cached(key, size);
    if (r.ready || r.pending || r.failed)
        return r;
    return thumbnail_request(key, make(), size);
}

// Kit helpers: copy a ready thumbnail into kit rows and cards (icon stays as the placeholder otherwise).
inline void apply_thumb(ThumbRow &row, const ThumbResult &t)
{
    if (t.ready)
    {
        row.texture = t.texture;
        row.has_texture = true;
    }
}
inline void apply_thumb(ThumbCard &card, const ThumbResult &t)
{
    if (t.ready)
    {
        card.texture = t.texture;
        card.has_texture = true;
    }
}

void thumbnail_invalidate(ThumbKey key); // drops both sizes; the next request decodes again
void thumbnails_clear();
// ReBuild hibernation (ui_hibernate.hpp): parks the workers, keeps queued work, frees resident textures.
void thumbnails_hibernate(bool suspend);
unsigned thumbnails_worker_count();
std::uint64_t thumbnails_vram_bytes(); // allocated texture pages

// The shell calls attach once after ImGui_ImplDX11_Init (same device and immediate context as ImGui) and
// detach before releasing the device. Without attach, requests still decode and show once attached.
void thumbnails_attach(ID3D11Device *device, ID3D11DeviceContext *context);
void thumbnails_detach();
void thumbnails_shutdown(); // detach, cancel and join workers (app exit)

struct ThumbBudget
{
    std::uint64_t ram_total = 0, vram_total = 0; // detected
    std::uint64_t gpu_bytes = 0, cpu_bytes = 0;  // cache budgets derived from them
    unsigned workers = 0, uploads_per_frame = 0;
    float upload_ms = 0;
};
struct ThumbStats
{
    unsigned resident = 0, decoded = 0, queued = 0, failed = 0, uploads_last_frame = 0;
    unsigned jobs = 0; // worker jobs (decodes and thumbnails_post work) waiting or running
    std::uint64_t gpu_used = 0, cpu_used = 0;
    ThumbBudget budget;
};
ThumbStats thumbnail_stats();
// Overrides (0 keeps the detected value). Mainly for tests and the Preferences page.
void thumbnails_set_budget(std::uint64_t gpu_bytes, std::uint64_t cpu_bytes, unsigned uploads_per_frame);

// ---- Lower level, shared with the Texture inspector and usable by modules ----
struct TextureInfo
{
    unsigned width = 0, height = 0, depth = 1, mips = 1, layers = 1, faces = 1, dxgi_format = 0;
    bool srgb = false, cube = false, volume = false;
    bool generated_mips = false; // non-DDS source, mips are box-filtered views
    std::uint64_t source_bytes = 0;
    std::string format; // "BC7", "RGBA8", "PNG"...
};
// Worker-thread safe; may read the file. Throws rsr::Error on unreadable or unsupported input.
TextureInfo texture_source_info(const ThumbSource &source);
// Full resolution decode of one mip (layer 0, face 0, slice 0 unless given). Worker-thread safe.
RgbaImage decode_texture_mip(const ThumbSource &source, unsigned mip, unsigned layer = 0);
// Keeps 1 GPU decoder for every decode_texture_mip call this thread makes while it lives, instead of a D3D device per
// call. Nests; does nothing on a thumbnail worker, which has its own.
class TextureDecodeSession
{
    struct State;
    std::unique_ptr<State> state;

  public:
    TextureDecodeSession();
    ~TextureDecodeSession();
    TextureDecodeSession(const TextureDecodeSession &) = delete;
    TextureDecodeSession &operator=(const TextureDecodeSession &) = delete;
};
// The plane decode_texture_mip decodes for a DDS or VTF source: 1 mip of 1 layer as a single-mip DX10 DDS, and the size
// it is read at. Taking it does no GPU work. Worker-thread safe; throws rsr::Error for any other kind of source.
struct TexturePlane
{
    std::vector<std::uint8_t> dds;
    unsigned width = 0, height = 0;
};
TexturePlane texture_mip_plane(const ThumbSource &source, unsigned mip, unsigned layer = 0);
// Decodes it as decode_texture_mip decodes the mip it was taken from. Worker-thread safe.
RgbaImage decode_texture_plane(const TexturePlane &plane);
struct DecodedPlane
{
    RgbaImage image;
    std::string problem; // why there is no image
};
// Decodes many planes on the 1 GPU decoder it keeps while it lives. Each plane goes through the same upload, shader and
// target format as decode_texture_plane, so its pixels are the same, but the planes are drawn side by side into shared
// targets that are read back together: 1 device and 1 wait for the GPU for all of them, not 1 of each per plane.
// Used by 1 thread at a time.
class TextureBatchDecoder
{
    struct State;
    std::unique_ptr<State> state;

  public:
    TextureBatchDecoder();
    // target_side: the edge of a shared target in texels. The default, and the most it can be, is the largest target
    // every D3D11 GPU takes; a smaller one only means more targets.
    explicit TextureBatchDecoder(unsigned target_side);
    ~TextureBatchDecoder();
    TextureBatchDecoder(const TextureBatchDecoder &) = delete;
    TextureBatchDecoder &operator=(const TextureBatchDecoder &) = delete;
    // 1 result per plane, in order. Throws when the GPU cannot be used at all; the next call starts over with a new
    // device.
    std::vector<DecodedPlane> decode(std::span<const TexturePlane> planes);
};
// Runs a job on the thumbnail worker pool; high priority jobs (inspector) run before thumbnails.
void thumbnails_post(std::function<void()> job, bool high_priority = false);
// True while the thumbnail pool is joining its workers (restart or process exit). A ThumbSource that blocks on
// another thread must give up then, or the join never returns.
bool thumbnails_stopping();
ID3D11Device *thumbnails_device();
ID3D11DeviceContext *thumbnails_context();
// Short DXGI format name ("BC7", "RGBA16F"); "DXGI n" when unknown.
const char *dxgi_format_name(unsigned dxgi_format);
// CPU helper for audio thumbnails: min/max waveform of mono samples in [-1,1].
RgbaImage render_waveform(std::span<const float> samples, unsigned width, unsigned height, ImU32 color);

// Headless self-test (thumbnails plus inspector); writes a gallery PNG when png_path is set.
void test_ui_thumbnails(const char *png_path = nullptr);
}
