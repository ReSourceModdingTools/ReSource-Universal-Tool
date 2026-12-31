#define NOMINMAX
// Original atlas authoring. S3 layout facts: authored TXAN/native EFCT contracts,
// UIMG v10 declarations; research credit r-ex/rexx, rika and RSX contributors.
#include "formats/atlas.hpp"
#include "foundation/job_log.hpp"
#include "formats/texture_export_options.hpp"
#include "formats/staging.hpp"
#include "foundation/guid.hpp"
#include "formats/auxiliary.hpp"
#include <formats/core/render/preview/efct_sheet_data.h>
#include <windows.h>
#include <wincodec.h>
#include <d3d11.h>
static_assert(rsr::atlas_dimension_limit == D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION);
#include <wrl/client.h>
#include <rapidjson/document.h>
#include <rapidjson/prettywriter.h>
#include <rapidjson/stringbuffer.h>
#include <bit>
#include <cmath>
#include <cstring>
#include <iostream>
#include <numeric>
#include <algorithm>
#include <set>
#include <sstream>
#pragma comment(lib, "windowscodecs.lib")
namespace rsr
{
namespace
{
using Microsoft::WRL::ComPtr;
using Doc = rapidjson::Document;
using Val = rapidjson::Value;
// Decoded RGBA must fit in the physical memory available when the stage runs.
std::uint64_t pixel_budget()
{
    return available_physical_memory();
}
// A literal costs nothing while the check passes; a string is read only after the check has filled it.
void need(bool ok, const char *text)
{
    if (!ok)
        throw Error("Atlas: " + std::string(text));
}
void need(bool ok, const std::string &text)
{
    if (!ok)
        throw Error("Atlas: " + std::string(text));
}
void hr(HRESULT code, const char *operation)
{
    if (FAILED(code))
        throw Error(std::string("Atlas: ") + operation + " failed (Windows " + std::to_string(unsigned(code)) + ")");
}
struct Apartment
{
    HRESULT status = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Apartment()
    {
        if (FAILED(status) && status != RPC_E_CHANGED_MODE)
            hr(status, "image apartment");
    }
    ~Apartment()
    {
        if (SUCCEEDED(status))
            CoUninitialize();
    }
};
struct DecoderCleanup
{
    ~DecoderCleanup() { release_texture_export_thread_resources(); }
};
void put(Bytes &b, std::size_t at, std::uint64_t n, unsigned count = 4)
{
    need(at <= b.size() && count <= b.size() - at, "binary output overflow");
    for (unsigned i = 0; i < count; ++i)
        b[at + i] = std::uint8_t(n >> (i * 8));
}
std::string stringify(const Val &d)
{
    rapidjson::StringBuffer buffer;
    rapidjson::PrettyWriter<rapidjson::StringBuffer> writer(buffer);
    d.Accept(writer);
    return buffer.GetString();
}
Bytes bytes(std::string_view text)
{
    return {text.begin(), text.end()};
}
std::uint32_t image_hash(std::string_view name)
{
    auto guid = string_to_guid(name);
    return std::uint32_t(guid) ^ std::uint32_t(guid >> 32);
}
AtlasImage wic_image(std::span<const std::uint8_t> data, const fs::path &path, std::string name)
{
    Apartment apartment;
    ComPtr<IWICImagingFactory> factory;
    hr(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
       "image factory");
    need(data.size() <= UINT32_MAX, "image input exceeds WIC address range");
    ComPtr<IWICStream> stream;
    hr(factory->CreateStream(&stream), "image stream");
    hr(stream->InitializeFromMemory(const_cast<BYTE *>(data.data()), DWORD(data.size())), "image memory");
    ComPtr<IWICBitmapDecoder> decoder;
    hr(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder), "image decode");
    UINT count = 0;
    hr(decoder->GetFrameCount(&count), "frame count");
    need(count == 1, path_text(path.filename()) + " holds several pictures. Save each one as its own file first");
    ComPtr<IWICBitmapFrameDecode> frame;
    hr(decoder->GetFrame(0, &frame), "image frame");
    AtlasImage out;
    out.name = std::move(name);
    out.source = path;
    hr(frame->GetSize(&out.width, &out.height), "image dimensions");
    need(out.width && out.height && std::uint64_t(out.width) * out.height * 4 <= pixel_budget(),
         "image exceeds available memory");
    ComPtr<IWICFormatConverter> converter;
    hr(factory->CreateFormatConverter(&converter), "RGBA converter");
    hr(converter->Initialize(frame.Get(), GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                             WICBitmapPaletteTypeCustom),
       "RGBA conversion");
    out.rgba.resize(std::size_t(out.width) * out.height * 4);
    hr(converter->CopyPixels(nullptr, out.width * 4, UINT(out.rgba.size()), out.rgba.data()), "image pixels");
    return out;
}
AtlasImage tga_image(std::span<const std::uint8_t> data, const fs::path &path, std::string name)
{
    View v{data};
    v.require(0, 18);
    need(v.u8(1) == 0, path_text(path.filename()) + " is a TGA with a color map. Save it as PNG or as a 24 or 32 bit TGA");
    need((v.u8(17) & 0xc0) == 0, path_text(path.filename()) + " is an interleaved TGA. Save it as PNG or as a plain TGA");
    const auto type = v.u8(2), bits = v.u8(16);
    need((type == 2 || type == 10) && (bits == 24 || bits == 32), path_text(path.filename()) + " is not a 24 or 32 bit TGA. Save it as PNG or as such a TGA");
    AtlasImage out;
    out.source = path;
    out.name = std::move(name);
    out.width = v.u16(12);
    out.height = v.u16(14);
    need(out.width && out.height && std::uint64_t(out.width) * out.height * 4 <= pixel_budget(),
         "TGA dimensions exceed available memory");
    out.rgba.resize(std::size_t(out.width) * out.height * 4);
    std::size_t cursor = 18 + v.u8(0), index = 0;
    const unsigned stride = bits / 8;
    const auto count = std::size_t(out.width) * out.height;
    auto pixel = [&](std::span<const std::uint8_t> p) {
        need(index < count, "TGA packet exceeds image");
        auto x = unsigned(index % out.width), y = unsigned(index / out.width);
        if (!(v.u8(17) & 0x20))
            y = out.height - 1 - y;
        if (v.u8(17) & 0x10)
            x = out.width - 1 - x;
        auto at = (std::size_t(y) * out.width + x) * 4;
        out.rgba[at] = p[2];
        out.rgba[at + 1] = p[1];
        out.rgba[at + 2] = p[0];
        out.rgba[at + 3] = stride == 4 ? p[3] : 255;
        ++index;
    };
    while (index < count)
    {
        unsigned n = 1;
        bool repeated = false;
        if (type == 10)
        {
            auto packet = v.u8(cursor++);
            n = (packet & 127) + 1;
            repeated = (packet & 128) != 0;
        }
        need(n <= count - index, "TGA packet runs beyond final pixel");
        if (repeated)
        {
            auto p = v.slice(cursor, stride).bytes;
            cursor += stride;
            while (n--)
                pixel(p);
        }
        else
            while (n--)
            {
                auto p = v.slice(cursor, stride).bytes;
                cursor += stride;
                pixel(p);
            }
    }
    return out;
}
struct Rect
{
    unsigned x, y, w, h;
};
bool inside(const Rect &a, const Rect &b)
{
    return a.x >= b.x && a.y >= b.y && a.x + a.w <= b.x + b.w && a.y + a.h <= b.y + b.h;
}
bool pack(const std::vector<AtlasImage> &images, unsigned width, unsigned height, unsigned padding,
          std::vector<AtlasRect> &result)
{
    std::vector<unsigned> order(images.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](unsigned a, unsigned b) {
        auto wa = std::max(images[a].width, images[a].height), wb = std::max(images[b].width, images[b].height);
        return wa != wb ? wa > wb
                        : std::uint64_t(images[a].width) * images[a].height >
                              std::uint64_t(images[b].width) * images[b].height;
    });
    std::vector<Rect> free{{0, 0, width, height}};
    result.clear();
    for (auto index : order)
    {
        const auto &image = images[index];
        unsigned w = image.width + padding * 2, h = image.height + padding * 2;
        std::size_t best = free.size();
        unsigned shortSide = UINT_MAX, longSide = UINT_MAX;
        for (std::size_t i = 0; i < free.size(); ++i)
            if (w <= free[i].w && h <= free[i].h)
            {
                auto a = std::min(free[i].w - w, free[i].h - h), b = std::max(free[i].w - w, free[i].h - h);
                if (a < shortSide || (a == shortSide && b < longSide))
                {
                    best = i;
                    shortSide = a;
                    longSide = b;
                }
            }
        if (best == free.size())
            return false;
        Rect used{free[best].x, free[best].y, w, h};
        result.push_back({index, used.x + padding, used.y + padding, image.width, image.height});
        std::vector<Rect> next;
        std::vector<bool> split;
        auto add = [&](Rect r, bool fresh) {
            next.push_back(r);
            split.push_back(fresh);
        };
        for (auto r : free)
        {
            if (r.x >= used.x + used.w || used.x >= r.x + r.w || r.y >= used.y + used.h || used.y >= r.y + r.h)
            {
                add(r, false);
                continue;
            }
            if (used.x > r.x)
                add({r.x, r.y, used.x - r.x, r.h}, true);
            if (used.x + used.w < r.x + r.w)
                add({used.x + used.w, r.y, r.x + r.w - used.x - used.w, r.h}, true);
            if (used.y > r.y)
                add({r.x, r.y, r.w, used.y - r.y}, true);
            if (used.y + used.h < r.y + r.h)
                add({r.x, used.y + used.h, r.w, r.y + r.h - used.y - used.h}, true);
        }
        // Untouched rectangles were already mutually non-redundant, so only pairs involving a new split need a
        // containment test. Duplicates keep the lowest index; removal is one compaction pass instead of erase().
        std::vector<bool> redundant(next.size(), false);
        for (std::size_t i = 0; i < next.size(); ++i)
            for (std::size_t j = 0; j < next.size(); ++j)
                if (i != j && (split[i] || split[j]) && inside(next[i], next[j]) &&
                    (!inside(next[j], next[i]) || j < i))
                {
                    redundant[i] = true;
                    break;
                }
        free.clear();
        for (std::size_t i = 0; i < next.size(); ++i)
            if (!redundant[i])
                free.push_back(next[i]);
    }
    std::sort(result.begin(), result.end(), [](auto &a, auto &b) { return a.input < b.input; });
    return true;
}
}

std::vector<AtlasImage> load_atlas_images(const std::vector<fs::path> &paths, AtlasProgress progress)
{
    DecoderCleanup cleanup;
    std::vector<AtlasImage> result;
    std::uint64_t aggregate = 0;
    std::set<fs::path> seen;
    for (unsigned index = 0; index < paths.size(); ++index)
    {
        const auto path = fs::absolute(paths[index]).lexically_normal();
        if (!seen.insert(path).second)
            continue;
        if (progress)
            progress(index, unsigned(paths.size()), path_text(path.filename()));
        rsr::job_log::Item reading("texture", path_text(path, false), true);
        need(fs::file_size(path) <= pixel_budget(), "source file exceeds available memory");
        auto source = read_file(path);
        auto ext = lower(path_text(path.extension()));
        auto name = path_text(path.stem());
        std::vector<AtlasImage> images;
        if (ext == ".dds" || ext == ".vtf")
        {
            TextureExportOptions options;
            options.format = TextureExportFormat::png;
            options.all_mips = false;
            options.mip = 0;
            options.include_metadata = false;
            auto decoded = ext == ".dds" ? export_texture_dds_options(source, name, options)
                                         : export_vtf_options(source, name, options);
            for (auto &file : decoded.files)
                if (lower(path_text(path_utf8(file.path).extension())) == ".png")
                    images.push_back(wic_image(
                        file.bytes, path, decoded.files.size() == 1 ? name : path_text(path_utf8(file.path).stem())));
        }
        else
            images.push_back(ext == ".tga" ? tga_image(source, path, name) : wic_image(source, path, name));
        need(!images.empty(), "no readable image plane in " + path_text(path));
        for (auto &image : images)
        {
            aggregate += image.rgba.size();
            need(aggregate <= pixel_budget(), "the images need more memory than is free. Use fewer images on 1 sheet");
            result.push_back(std::move(image));
        }
    }
    if (progress)
        progress(unsigned(paths.size()), unsigned(paths.size()), "Packing images");
    return result;
}
AtlasResult create_atlas(std::vector<AtlasImage> images, AtlasOptions options)
{
    need(!images.empty(), "add images first");
    need(images.size() <= 65535, "1 sheet holds at most 65535 images");
    need(options.maximum <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && std::has_single_bit(options.maximum),
         "the maximum size must be a power of 2 and no larger than " +
             std::to_string(D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION));
    need(options.extrusion <= options.padding, "extrude cannot be larger than the padding");
    need(!options.size || (std::has_single_bit(options.size) && options.size <= options.maximum),
         "the sheet size must be a power of 2 and no larger than the maximum");
    std::set<std::uint32_t> hashes;
    std::uint64_t stringBytes = 0, area = 0, pixels = 0;
    for (auto &image : images)
    {
        need(image.width && image.height && std::uint64_t(image.width) * image.height * 4 == image.rgba.size(),
             "invalid source RGBA extent");
        need(image.width + 2 * options.padding <= options.maximum &&
                 image.height + 2 * options.padding <= options.maximum,
             image.name + " is " + std::to_string(image.width) + " x " + std::to_string(image.height) +
                 " and does not fit with its padding. The largest sheet allowed is " + std::to_string(options.maximum));
        checked_relative(image.name);
        need(hashes.insert(image_hash(image.name)).second, "2 images have the name " + image.name + ". Give 1 of them another name");
        stringBytes += image.name.size() + 1;
        area += std::uint64_t(image.width) * image.height;
        pixels += image.rgba.size();
        need(pixels <= pixel_budget(), "the images need more memory than is free. Use fewer images on 1 sheet");
    }
    if (options.mode == AtlasMode::ui)
    {
        const unsigned capacity = atlas_ui_capacity(options.expanded_ui_registry);
        need(options.existing_ui_entries <= capacity && images.size() <= capacity - options.existing_ui_entries,
             "there is room for " + std::to_string(capacity - std::min(capacity, options.existing_ui_entries)) +
                 " more UI images and this sheet has " + std::to_string(images.size()) +
                 ". Use fewer images, or raise the UI image limit with the plugin of Asset Limit Expansion");
        need(stringBytes < 65535,
             "the image names are too long together. Shorten them or split the sheet");
    }
    else
    {
        need(images.size() <= 256, "a flipbook holds at most 256 frames");
        need(std::isfinite(options.duration) && options.duration > 0,
             "the duration of the flipbook must be more than 0");
        for (auto &image : images)
            need(image.width == images[0].width && image.height == images[0].height,
                 "all frames of a flipbook must have the same size. " + image.name + " is " + std::to_string(image.width) +
                     " x " + std::to_string(image.height) + ", the first frame is " +
                     std::to_string(images[0].width) + " x " + std::to_string(images[0].height));
    }
    AtlasResult result;
    result.options = options;
    result.images = std::move(images);
    unsigned size = options.size ? options.size : 64;
    bool custom = options.custom_width || options.custom_height;
    need(!custom || (options.custom_width && options.custom_height && options.custom_width <= options.maximum &&
                     options.custom_height <= options.maximum),
         "width and height must be more than 0 and no larger than the maximum");
    unsigned width = custom ? options.custom_width : size, height = custom ? options.custom_height : size;
    while (!pack(result.images, width, height, options.padding, result.rects))
    {
        need(!custom && !options.size && size < options.maximum,
             "the images do not fit. Choose Automatic or a larger size, or use fewer images");
        size *= 2;
        width = height = size;
    }
    result.width = width;
    result.height = height;
    result.rgba.assign(std::size_t(width) * height * 4, 0);
    result.occupancy = double(area) / (double(width) * height);
    for (const auto &r : result.rects)
    {
        const auto &image = result.images[r.input];
        const int border = int(options.extrusion);
        for (int y = -border; y < int(r.height) + border; ++y)
        {
            const auto sy = unsigned(std::clamp(y, 0, int(r.height) - 1));
            const auto *row = image.rgba.data() + std::size_t(sy) * r.width * 4;
            auto *dest = result.rgba.data() + (std::size_t(int(r.y) + y) * width + r.x) * 4;
            // Interior row in one copy; extruded edge texels repeat the first/last source pixel.
            std::memcpy(dest, row, std::size_t(r.width) * 4);
            for (int x = 1; x <= border; ++x)
            {
                std::memcpy(dest - std::ptrdiff_t(x) * 4, row, 4);
                std::memcpy(dest + (std::size_t(r.width) + x - 1) * 4, row + (std::size_t(r.width) - 1) * 4, 4);
            }
        }
    }
    return result;
}
Bytes atlas_dds(unsigned width, unsigned height, std::span<const std::uint8_t> rgba, bool srgb, unsigned layers)
{
    need(width && height && layers && layers <= D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION &&
             std::uint64_t(width) * height * layers * 4 == rgba.size() && rgba.size() <= pixel_budget(),
         "invalid DDS atlas/array extent");
    Bytes out(148);
    put(out, 0, 0x20534444);
    put(out, 4, 124);
    put(out, 8, 0x100f);
    put(out, 12, height);
    put(out, 16, width);
    put(out, 20, width * 4);
    put(out, 28, 1);
    put(out, 76, 32);
    put(out, 80, 4);
    put(out, 84, 0x30315844);
    put(out, 108, layers > 1 ? 0x1008 : 0x1000);
    put(out, 128, srgb ? 29 : 28);
    put(out, 132, 3);
    put(out, 140, layers);
    out.insert(out.end(), rgba.begin(), rgba.end());
    return out;
}
std::string atlas_metadata(const AtlasResult &atlas, std::string_view name)
{
    Doc d;
    d.SetObject();
    auto &a = d.GetAllocator();
    d.AddMember("schema", "resource-atlas-v1", a);
    d.AddMember("target", "apex-s3", a);
    d.AddMember("name", Val(name.data(), rapidjson::SizeType(name.size()), a), a);
    d.AddMember("mode", Val(atlas.options.mode == AtlasMode::ui ? "ui" : "particles", a), a);
    d.AddMember("width", atlas.width, a);
    d.AddMember("height", atlas.height, a);
    d.AddMember("padding", atlas.options.padding, a);
    d.AddMember("extrusion", atlas.options.extrusion, a);
    d.AddMember("srgb", atlas.options.srgb, a);
    d.AddMember("keepDevOnly", true, a);
    d.AddMember("requiresAtlasLimitPlugin", atlas.options.expanded_ui_registry, a);
    d.AddMember("reservedExistingUiEntries", atlas.options.existing_ui_entries, a);
    d.AddMember("rotated", false, a);
    d.AddMember("trimmed", false, a);
    d.AddMember("occupancy", atlas.occupancy, a);
    Val frames(rapidjson::kArrayType);
    for (auto &r : atlas.rects)
    {
        const auto &source = atlas.images[r.input];
        Val row(rapidjson::kObjectType);
        row.AddMember("name", Val(source.name.c_str(), a), a);
        row.AddMember("source", Val(path_text(source.source).c_str(), a), a);
        row.AddMember("index", r.input, a);
        row.AddMember("hash", image_hash(source.name), a);
        row.AddMember("x", r.x, a);
        row.AddMember("y", r.y, a);
        row.AddMember("width", r.width, a);
        row.AddMember("height", r.height, a);
        Val uv(rapidjson::kArrayType);
        uv.PushBack(double(r.x) / atlas.width, a)
            .PushBack(double(r.y) / atlas.height, a)
            .PushBack(double(r.x + r.width) / atlas.width, a)
            .PushBack(double(r.y + r.height) / atlas.height, a);
        row.AddMember("uv", uv, a);
        frames.PushBack(row, a);
    }
    d.AddMember("images", frames, a);
    return stringify(d);
}
void export_atlas(const AtlasResult &atlas, const fs::path &destination, std::string_view name,
                  std::vector<OutputFile> companions)
{
    need(!name.empty() && name.size() <= 64 &&
             std::all_of(name.begin(), name.end(),
                         [](unsigned char c) {
                             return c >= 'a' && c <= 'z' || c >= 'A' && c <= 'Z' || c >= '0' && c <= '9' || c == '_' ||
                                    c == '-';
                         }),
         "the name of the sheet needs 1 to 64 letters, numbers, underscores or hyphens");
    const std::string stem(name), texture = "texture/atlases/" + stem + ".rpak",
                                  ui = "ui_image/atlases/" + stem + ".rpak",
                                  animation = "texture_anim/" + stem + ".rpak";
    ExportResult output;
    output.files = std::move(companions);
    auto png = encode_texture_png(atlas.width, atlas.height, atlas.rgba);
    output.files.push_back({stem + ".png", std::move(png)});
    output.files.push_back({stem + ".atlas.json", bytes(atlas_metadata(atlas, name))});
    Doc build;
    build.SetObject();
    auto &a = build.GetAllocator();
    build.AddMember("name", Val(stem.c_str(), a), a);
    build.AddMember("version", 8, a);
    build.AddMember("keepDevOnly", true, a);
    build.AddMember("requiresAtlasLimitPlugin", atlas.options.expanded_ui_registry, a);
    build.AddMember("reservedExistingUiEntries", atlas.options.existing_ui_entries, a);
    build.AddMember("assetsDir", Val(path_text(fs::absolute(destination), false).c_str(), a), a);
    build.AddMember("outputDir", Val(path_text(fs::absolute(destination) / "packed", false).c_str(), a), a);
    Val files(rapidjson::kArrayType);
    if (atlas.options.mode == AtlasMode::ui)
    {
        output.files.push_back(
            {"texture/atlases/" + stem + ".dds", atlas_dds(atlas.width, atlas.height, atlas.rgba, atlas.options.srgb)});
        Val entry(rapidjson::kObjectType);
        entry.AddMember("_type", "uimg", a);
        entry.AddMember("_path", Val(ui.c_str(), a), a);
        entry.AddMember("atlas", Val(texture.c_str(), a), a);
        entry.AddMember("unkCount", 0, a);
        Val images(rapidjson::kArrayType);
        for (auto &r : atlas.rects)
        {
            Val item(rapidjson::kObjectType);
            item.AddMember("path", Val(atlas.images[r.input].name.c_str(), a), a);
            item.AddMember("posX", r.x, a);
            item.AddMember("posY", r.y, a);
            item.AddMember("width", r.width, a);
            item.AddMember("height", r.height, a);
            images.PushBack(item, a);
        }
        entry.AddMember("images", images, a);
        output.files.push_back({"ui_image/atlases/" + stem + ".json", bytes(stringify(entry))});
        files.PushBack(entry, a);
    }
    else
    {
        const auto &first = atlas.images.front();
        Bytes frames;
        for (auto &image : atlas.images)
            frames.insert(frames.end(), image.rgba.begin(), image.rgba.end());
        output.files.push_back(
            {"texture/atlases/" + stem + ".dds",
             atlas_dds(first.width, first.height, frames, atlas.options.srgb, unsigned(atlas.images.size()))});
        Bytes txan(28 + atlas.images.size());
        put(txan, 0, 0x4e415854);
        put(txan, 4, 1, 2);
        put(txan, 6, 1, 2);
        put(txan, 8, 1);
        put(txan, 12, atlas.images.size());
        put(txan, 16, 0, 2);
        put(txan, 18, atlas.images.size(), 2);
        put(txan, 20, std::bit_cast<std::uint32_t>(atlas.options.duration));
        put(txan, 24, atlas.options.loop ? 1 : 0, 2);
        for (unsigned i = 0; i < atlas.images.size(); ++i)
            txan[28 + i] = std::uint8_t(i);
        (void)EfctSheetData::Decode(std::span<const std::uint8_t>(txan).subspan(16, 12), 1,
                                    std::span<const std::uint8_t>(txan).subspan(28), unsigned(atlas.images.size()));
        output.files.push_back({"texture_anim/" + stem + ".txan", std::move(txan)});
        for (auto pair : {std::pair{"txtr", texture}, std::pair{"txan", animation}})
        {
            Val entry(rapidjson::kObjectType);
            entry.AddMember("_type", Val(pair.first, a), a);
            entry.AddMember("_path", Val(pair.second.c_str(), a), a);
            files.PushBack(entry, a);
        }
    }
    build.AddMember("files", files, a);
    output.files.push_back({"build.json", bytes(stringify(build))});
    StagedExport stage(destination);
    stage.accept(std::move(output));
    stage.publish(atlas_metadata(atlas, name));
}
SavedAtlas open_atlas(const fs::path &file)
{
    const auto input = read_file(file);
    Doc d;
    d.Parse(reinterpret_cast<const char *>(input.data()), input.size());
    const auto text = [](const auto &row, const char *key) {
        return row.HasMember(key) && row[key].IsString() ? std::string(row[key].GetString()) : std::string();
    };
    need(!d.HasParseError() && d.IsObject() && text(d, "schema") == "resource-atlas-v1" && d.HasMember("images") &&
             d["images"].IsArray(),
         "This is not a saved sheet. Choose the .atlas.json file in the folder of the sheet.");
    SavedAtlas out;
    out.name = text(d, "name");
    auto &options = out.options;
    const auto number = [&](const char *key, unsigned &value) {
        if (d.HasMember(key) && d[key].IsUint())
            value = d[key].GetUint();
    };
    const auto flag = [&](const char *key, bool &value) {
        if (d.HasMember(key) && d[key].IsBool())
            value = d[key].GetBool();
    };
    options.mode = text(d, "mode") == "particles" ? AtlasMode::particles : AtlasMode::ui;
    number("padding", options.padding);
    number("extrusion", options.extrusion);
    number("reservedExistingUiEntries", options.existing_ui_entries);
    flag("srgb", options.srgb);
    flag("requiresAtlasLimitPlugin", options.expanded_ui_registry);
    if (options.mode == AtlasMode::particles)
        if (const auto animation = file.parent_path() / "texture_anim" / path_utf8(out.name + ".txan");
            fs::is_regular_file(animation))
        { // length and loop are in the animation that export_atlas writes beside the sheet
            const auto txan = read_file(animation);
            const View v{txan};
            options.duration = std::bit_cast<float>(v.u32(20));
            options.loop = v.u16(24) != 0;
            need(std::isfinite(options.duration) && options.duration > 0,
                 "The length stored in " + out.name + ".txan is damaged");
        }
    // An image file with several planes makes several images of the sheet, one after another.
    std::map<unsigned, std::pair<std::string, std::string>> ordered;
    for (const auto &image : d["images"].GetArray())
        if (image.IsObject() && image.HasMember("index") && image["index"].IsUint())
            ordered[image["index"].GetUint()] = {text(image, "source"), text(image, "name")};
    std::map<std::string, std::size_t> known; // place in out.sources; past its end: missing
    for (const auto &[index, image] : ordered)
    {
        const auto path = path_utf8(image.first).lexically_normal();
        if (auto it = known.find(image.first); it != known.end())
        {
            if (it->second < out.names.size())
                out.names[it->second] = path_text(path.stem());
            continue;
        }
        std::error_code ec;
        if (!fs::is_regular_file(path, ec))
        {
            known.emplace(image.first, SIZE_MAX);
            out.missing.push_back(image.second);
            continue;
        }
        known.emplace(image.first, out.sources.size());
        out.sources.push_back(path);
        out.names.push_back(image.second);
    }
    need(!out.sources.empty(), "None of the images of this sheet are where they were: " + path_text(file, false));
    return out;
}
// Classic RUI's native canvas frame covers the full widget. Rasterize
// independently positioned layers into that frame before packing their sprites.
static void place_canvas_layers(std::vector<AtlasImage> &images, const fs::path &file)
{
    auto input = read_file(file);
    Doc config;
    config.Parse(reinterpret_cast<const char *>(input.data()), input.size());
    need(config.IsObject() && config.HasMember("width") && config["width"].IsUint() && config.HasMember("height") &&
             config["height"].IsUint() && config.HasMember("layers") && config["layers"].IsArray() &&
             config["layers"].Size() == images.size(),
         "invalid canvas image layout");
    const unsigned w = config["width"].GetUint(), h = config["height"].GetUint();
    need(w && h && w <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION && h <= D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION &&
             std::uint64_t(w) * h * images.size() * 4 <= pixel_budget(),
         "canvas images exceed available memory");
    for (unsigned i = 0; i < images.size(); ++i)
    {
        const auto &row = config["layers"][i];
        if (row.IsNull())
            continue; // This image uses native live geometry.
        need(row.IsArray() && row.Size() == 5 &&
                 std::all_of(row.Begin(), row.End(),
                             [](const Val &n) { return n.IsNumber() && std::isfinite(n.GetDouble()); }),
             "invalid canvas image bounds");
        const double x = row[0].GetDouble() * w, y = row[1].GetDouble() * h;
        const double width = row[2].GetDouble() * w, height = row[3].GetDouble() * h;
        const double opacity = row[4].GetDouble();
        need(x >= 0 && y >= 0 && width > 0 && height > 0 && x + width <= w + 1e-4 && y + height <= h + 1e-4 &&
                 opacity >= 0 && opacity <= 1,
             "image must fit the canvas");
        auto &image = images[i];
        Bytes canvas(std::size_t(w) * h * 4);
        for (unsigned py = unsigned(y); py < std::min(h, unsigned(std::ceil(y + height))); ++py)
        {
            for (unsigned px = unsigned(x); px < std::min(w, unsigned(std::ceil(x + width))); ++px)
            {
                const auto sx = std::clamp((px + .5 - x) / width * image.width - .5, 0., double(image.width - 1));
                const auto sy = std::clamp((py + .5 - y) / height * image.height - .5, 0., double(image.height - 1));
                const unsigned u = unsigned(sx), v = unsigned(sy);
                const double fx = sx - u, fy = sy - v;
                double value[4]{};
                for (unsigned dy = 0; dy < 2; ++dy)
                {
                    for (unsigned dx = 0; dx < 2; ++dx)
                    {
                        const auto offset = (std::size_t(std::min(v + dy, image.height - 1)) * image.width +
                                             std::min(u + dx, image.width - 1)) *
                                            4;
                        const double weight = (dx ? fx : 1 - fx) * (dy ? fy : 1 - fy) * image.rgba[offset + 3];
                        value[3] += weight;
                        for (unsigned c = 0; c < 3; ++c)
                            value[c] += weight * image.rgba[offset + c];
                    }
                }
                const double coverage = std::max(0., std::min(px + 1., x + width) - std::max(double(px), x)) *
                                        std::max(0., std::min(py + 1., y + height) - std::max(double(py), y));
                const auto dst = (std::size_t(py) * w + px) * 4;
                canvas[dst + 3] = std::uint8_t(std::lround(value[3] * opacity * coverage));
                if (canvas[dst + 3])
                    for (unsigned c = 0; c < 3; ++c)
                        canvas[dst + c] = std::uint8_t(std::lround(value[c] / value[3]));
            }
        }
        image.width = w;
        image.height = h;
        image.rgba = std::move(canvas);
    }
}

int run_atlas_cli(const std::vector<std::string> &args)
{
    if (!args.empty() && args[0] == "inspect")
    {
        Doc report;
        report.SetObject();
        auto &allocator = report.GetAllocator();
        Val atlases(rapidjson::kArrayType);
        std::set<std::uint64_t> seen;
        std::uint64_t total = 0;
        for (std::size_t i = 1; i < args.size(); ++i)
        {
            auto package = open_rpak(path_utf8(args[i]));
            auto view = package.view();
            for (auto &asset : package.assets)
                if (asset.type == "uimg" && seen.insert(asset.guid).second)
                {
                    auto document = inspect_auxiliary(package, asset);
                    Val item(rapidjson::kObjectType);
                    item.AddMember("package", Val(path_text(package.path).c_str(), allocator), allocator);
                    item.AddMember("guid", Val(hex64(asset.guid).c_str(), allocator), allocator);
                    item.AddMember("images", unsigned(document.rows.size()), allocator);
                    item.AddMember("width", view.u16(asset.header.offset + 8), allocator);
                    item.AddMember("height", view.u16(asset.header.offset + 10), allocator);
                    total += document.rows.size();
                    atlases.PushBack(item, allocator);
                }
        }
        report.AddMember("atlases", atlases, allocator);
        report.AddMember("totalImages", total, allocator);
        report.AddMember("stockSharedImageCapacity", 8192, allocator);
        std::cout << stringify(report) << '\n';
        return 0;
    }
    std::vector<fs::path> paths;
    AtlasOptions options;
    fs::path out, canvasLayout;
    std::string name = "atlas";
    bool help = false;
    for (std::size_t i = 0; i < args.size(); ++i)
    {
        const auto &arg = args[i];
        auto value = [&]() {
            need(++i < args.size(), "missing value for " + arg);
            return args[i];
        };
        if (arg == "--help" || arg == "-h")
            help = true;
        else if (arg == "--mode")
        {
            auto mode = value();
            need(mode == "ui" || mode == "particles", "mode must be ui or particles");
            options.mode = mode == "ui" ? AtlasMode::ui : AtlasMode::particles;
        }
        else if (arg == "--out")
            out = path_utf8(value());
        else if (arg == "--name")
            name = value();
        else if (arg == "--canvas-layout")
            canvasLayout = path_utf8(value());
        else if (arg == "--size")
            options.size = unsigned(std::stoul(value()));
        else if (arg == "--width")
            options.custom_width = unsigned(std::stoul(value()));
        else if (arg == "--height")
            options.custom_height = unsigned(std::stoul(value()));
        else if (arg == "--max-size")
            options.maximum = unsigned(std::stoul(value()));
        else if (arg == "--padding")
            options.padding = unsigned(std::stoul(value()));
        else if (arg == "--extrusion")
            options.extrusion = unsigned(std::stoul(value()));
        else if (arg == "--duration")
            options.duration = std::stof(value());
        else if (arg == "--linear")
            options.srgb = false;
        else if (arg == "--no-loop")
            options.loop = false;
        else if (arg == "--expanded-ui-registry")
            options.expanded_ui_registry = true;
        else if (arg == "--existing-ui-images")
            options.existing_ui_entries = unsigned(std::stoul(value()));
        else if (arg.starts_with("--"))
            throw Error("Atlas: unknown option " + arg);
        else
            paths.push_back(path_utf8(arg));
    }
    if (help)
    {
        std::cout << "ReSource Texture Atlas Creator\n"
                     " atlas IMAGE... --out NEW_DIRECTORY [--mode ui|particles] [--name atlas]\n"
                     " [--size N | --width W --height H] [--max-size 4096] [--padding 4] [--extrusion 4]"
                     " [--duration 1] [--linear] [--no-loop] [--existing-ui-images N] [--expanded-ui-registry]\n"
                     " UI: resident 2D DDS + UIMG recipe, keepDevOnly=true."
                     " Particles: equal-size DDS array + TXAN v1.\n";
        return 0;
    }
    need(!out.empty(), "choose a fresh output directory");
    auto images = load_atlas_images(paths);
    if (!canvasLayout.empty())
    {
        need(options.mode == AtlasMode::ui, "canvas placement requires a UI atlas");
        place_canvas_layers(images, canvasLayout);
    }
    auto result = create_atlas(std::move(images), options);
    export_atlas(result, out, name);
    std::cout << atlas_metadata(result, name) << '\n';
    return 0;
}
}
