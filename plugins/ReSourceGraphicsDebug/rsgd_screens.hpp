// Pictures of the finished frame: 1 or a series, saved as PNG, and contact sheets of a folder of pictures.
// The game keeps running: a frame is copied on the GPU, read back when the copy is ready and encoded on other threads.
#pragma once
#include <windows.h>
#include <d3d11_1.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
#include <rapidjson/document.h>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
namespace rsgd_screens
{
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;
inline void Check(HRESULT hr, const char *what)
{
    if (FAILED(hr))
    {
        char code[16];
        sprintf_s(code, "0x%08X", unsigned(hr));
        throw std::runtime_error(std::string(what) + " failed: " + code);
    }
}
struct ComScope
{
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope()
    {
        if (SUCCEEDED(hr))
            CoUninitialize();
    }
};
inline ComPtr<IWICImagingFactory> Factory()
{
    ComPtr<IWICImagingFactory> factory;
    Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
          "Image factory");
    return factory;
}
inline std::string Utf8(const std::wstring &text)
{
    std::string out(size_t(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr)),
                    '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}
inline std::wstring Wide(const std::string &text)
{
    std::wstring out(size_t(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0)), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()));
    return out;
}
// The readable formats a back buffer can have, as the image library names them.
inline WICPixelFormatGUID PixelFormat(DXGI_FORMAT format)
{
    switch (format)
    {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS:
    case DXGI_FORMAT_R8G8B8A8_UNORM:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        return GUID_WICPixelFormat32bppRGBA;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        return GUID_WICPixelFormat32bppBGRA;
    case DXGI_FORMAT_R10G10B10A2_UNORM:
        return GUID_WICPixelFormat32bppRGBA1010102;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
        return GUID_WICPixelFormat64bppRGBAHalf;
    default:
        throw std::runtime_error("The frame has a format that cannot be saved: DXGI " + std::to_string(int(format)));
    }
}
// Written under another name first, so a reader never sees half a file.
inline void WritePng(IWICImagingFactory *factory, IWICBitmapSource *picture, const fs::path &path)
{
    ComPtr<IWICBitmapSource> plain;
    Check(WICConvertBitmapSource(GUID_WICPixelFormat24bppBGR, picture, &plain), "Picture conversion");
    const fs::path part = path.wstring() + L".part";
    {
        ComPtr<IWICStream> stream;
        Check(factory->CreateStream(&stream), "Picture stream");
        Check(stream->InitializeFromFilename(part.c_str(), GENERIC_WRITE), "Opening the picture file");
        ComPtr<IWICBitmapEncoder> encoder;
        Check(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "PNG encoder");
        Check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "PNG encoder start");
        ComPtr<IWICBitmapFrameEncode> frame;
        Check(encoder->CreateNewFrame(&frame, nullptr), "PNG frame");
        Check(frame->Initialize(nullptr), "PNG frame start");
        Check(frame->WriteSource(plain.Get(), nullptr), "PNG pixels");
        Check(frame->Commit(), "PNG frame end");
        Check(encoder->Commit(), "PNG end");
    }
    fs::rename(part, path);
}
struct Shot
{
    std::wstring file;
    uint64_t frame = 0;
    double ms = 0;
    double time = 0; // ms since 1970, like the times of the log lines
    unsigned width = 0, height = 0;
};
inline ComPtr<IWICBitmapSource> Load(IWICImagingFactory *factory, const fs::path &path)
{
    ComPtr<IWICBitmapDecoder> decoder;
    Check(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand,
                                             &decoder),
          "Opening a picture");
    ComPtr<IWICBitmapFrameDecode> frame;
    Check(decoder->GetFrame(0, &frame), "Reading a picture");
    return frame;
}
// All pictures on 1 page in reading order, each with its label below. Columns 0 makes the page about square.
inline void ContactSheet(const std::vector<fs::path> &pictures, const std::vector<std::wstring> &labels,
                         const fs::path &output, unsigned columns, unsigned tileWidth)
{
    if (pictures.empty())
        throw std::runtime_error("There are no pictures for a contact sheet");
    if (!tileWidth)
        throw std::runtime_error("The tiles of a contact sheet need a width");
    ComScope com;
    auto factory = Factory();
    const unsigned count = unsigned(pictures.size());
    if (!columns)
        columns = unsigned(std::ceil(std::sqrt(double(count))));
    columns = std::min(columns, count);
    const unsigned rows = (count + columns - 1) / columns, gap = 6, text = 20;
    std::vector<unsigned> heights(count);
    unsigned tileHeight = 1;
    for (unsigned i = 0; i < count; ++i)
    {
        UINT w{}, h{};
        Check(Load(factory.Get(), pictures[i])->GetSize(&w, &h), "Picture size");
        heights[i] = std::max(1u, unsigned(std::lround(double(tileWidth) * h / w)));
        tileHeight = std::max(tileHeight, heights[i]);
    }
    const uint64_t width = uint64_t(columns) * (tileWidth + gap) + gap,
                   height = uint64_t(rows) * (tileHeight + text + gap) + gap;
    // A bitmap holds its size in signed 32 bits and the image library its byte count in 32 bits.
    if (width * height * 4 > INT_MAX)
        throw std::runtime_error("The contact sheet would be too large. Use fewer pictures or narrower tiles");
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = LONG(width);
    info.bmiHeader.biHeight = -LONG(height);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    struct Page
    {
        HDC dc = CreateCompatibleDC(nullptr);
        HBITMAP bitmap{};
        HGDIOBJ old{};
        HFONT font{};
        ~Page()
        {
            if (old)
                SelectObject(dc, old);
            if (bitmap)
                DeleteObject(bitmap);
            if (font)
                DeleteObject(font);
            DeleteDC(dc);
        }
    } page;
    BYTE *pixels{};
    page.bitmap = CreateDIBSection(page.dc, &info, DIB_RGB_COLORS, reinterpret_cast<void **>(&pixels), nullptr, 0);
    if (!page.bitmap)
        throw std::runtime_error("There is not enough memory for the contact sheet");
    page.old = SelectObject(page.dc, page.bitmap);
    const unsigned stride = unsigned(width * 4);
    for (size_t i = 0; i < size_t(stride) * height; i += 4)
        *reinterpret_cast<uint32_t *>(pixels + i) = 0xFF161616;
    auto corner = [&](unsigned i) {
        return POINT{LONG(gap + (i % columns) * (tileWidth + gap)),
                     LONG(gap + (i / columns) * (tileHeight + text + gap))};
    };
    std::atomic<unsigned> next{};
    std::mutex errorMutex;
    std::string error;
    auto work = [&] {
        ComScope own;
        try
        {
            auto tools = Factory();
            for (unsigned i; (i = next++) < count;)
            {
                ComPtr<IWICBitmapSource> plain;
                Check(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGR, Load(tools.Get(), pictures[i]).Get(), &plain),
                      "Picture conversion");
                ComPtr<IWICBitmapScaler> scaled;
                Check(tools->CreateBitmapScaler(&scaled), "Picture scaler");
                Check(scaled->Initialize(plain.Get(), tileWidth, heights[i], WICBitmapInterpolationModeFant),
                      "Picture scaling");
                const POINT at = corner(i);
                BYTE *start = pixels + size_t(at.y) * stride + size_t(at.x) * 4;
                Check(scaled->CopyPixels(nullptr, stride, (heights[i] - 1) * stride + tileWidth * 4, start),
                      "Picture tile");
            }
        }
        catch (const std::exception &e)
        {
            std::lock_guard lock(errorMutex);
            error = e.what();
            next = count;
        }
    };
    {
        std::vector<std::jthread> threads;
        for (unsigned i = 0; i < std::min(count, std::max(1u, std::thread::hardware_concurrency())); ++i)
            threads.emplace_back(work);
    }
    if (!error.empty())
        throw std::runtime_error(error);
    page.font = CreateFontW(-14, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
    auto oldFont = SelectObject(page.dc, page.font);
    SetBkMode(page.dc, TRANSPARENT);
    SetTextColor(page.dc, RGB(225, 225, 225));
    for (unsigned i = 0; i < count && i < labels.size(); ++i)
    {
        const POINT at = corner(i);
        RECT area{at.x, LONG(at.y + tileHeight), LONG(at.x + tileWidth), LONG(at.y + tileHeight + text)};
        DrawTextW(page.dc, labels[i].c_str(), int(labels[i].size()), &area,
                  DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    SelectObject(page.dc, oldFont);
    GdiFlush();
    ComPtr<IWICBitmap> sheet;
    Check(factory->CreateBitmapFromMemory(UINT(width), UINT(height), GUID_WICPixelFormat32bppBGR, stride,
                                          UINT(stride * height), pixels, &sheet),
          "Contact sheet");
    WritePng(factory.Get(), sheet.Get(), output);
}
// 1 order from RUT or the panel.
struct Order
{
    unsigned count = 1, columns = 0, tileWidth = 480;
    double intervalMs = 0;
    bool sheet = false;
    fs::path folder;
};
class Series
{
    struct Copy
    {
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC desc{};
        size_t shot = 0;
    };
    struct Picture
    {
        std::vector<BYTE> pixels;
        unsigned pitch = 0;
        DXGI_FORMAT format{};
        Shot shot;
    };
    Order order;
    std::vector<Shot> shots;
    std::deque<Copy> copies;
    std::vector<ComPtr<ID3D11Texture2D>> spare;
    std::deque<Picture> waiting;
    std::vector<std::jthread> workers;
    std::mutex mutex;
    std::condition_variable changed;
    unsigned encoding = 0;
    bool ended = false, running = false;
    std::string error;
    double first = 0;
    std::jthread ending;

    static double Now()
    {
        LARGE_INTEGER now{}, rate{};
        QueryPerformanceCounter(&now);
        QueryPerformanceFrequency(&rate);
        return 1000. * double(now.QuadPart) / double(rate.QuadPart);
    }
    static double Clock()
    {
        FILETIME now{};
        GetSystemTimePreciseAsFileTime(&now);
        const uint64_t ticks = uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime;
        return double(ticks - 116444736000000000ull) / 10000.;
    }
    void Fail(const std::string &what)
    {
        std::lock_guard lock(mutex);
        if (error.empty())
            error = what;
    }
    void Encode()
    {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        ComScope com;
        for (;;)
        {
            Picture picture;
            {
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return ended || !waiting.empty(); });
                if (waiting.empty())
                    return;
                picture = std::move(waiting.front());
                waiting.pop_front();
                ++encoding;
            }
            try
            {
                auto factory = Factory();
                ComPtr<IWICBitmap> bitmap;
                Check(factory->CreateBitmapFromMemory(picture.shot.width, picture.shot.height,
                                                      PixelFormat(picture.format), picture.pitch,
                                                      UINT(picture.pixels.size()), picture.pixels.data(), &bitmap),
                      "Picture");
                WritePng(factory.Get(), bitmap.Get(), order.folder / picture.shot.file);
            }
            catch (const std::exception &e)
            {
                Fail(e.what());
            }
            {
                std::lock_guard lock(mutex);
                --encoding;
            }
            changed.notify_all();
        }
    }
    void Read(ID3D11DeviceContext *context, bool wait)
    {
        while (!copies.empty())
        {
            auto &copy = copies.front();
            D3D11_MAPPED_SUBRESOURCE mapped{};
            const HRESULT hr =
                context->Map(copy.texture.Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (hr == DXGI_ERROR_WAS_STILL_DRAWING)
                return;
            Check(hr, "Reading the frame back");
            Picture picture;
            try
            {
                picture.pixels.resize(size_t(mapped.RowPitch) * copy.desc.Height);
                memcpy(picture.pixels.data(), mapped.pData, picture.pixels.size());
            }
            catch (...)
            {
                context->Unmap(copy.texture.Get(), 0);
                throw;
            }
            context->Unmap(copy.texture.Get(), 0);
            picture.pitch = mapped.RowPitch;
            picture.format = copy.desc.Format;
            picture.shot = shots[copy.shot];
            spare.push_back(std::move(copy.texture));
            copies.pop_front();
            {
                // Memory stays bounded: when every encoder is busy and has its next picture, the game waits for one.
                std::unique_lock lock(mutex);
                changed.wait(lock, [&] { return waiting.size() < workers.size(); });
                waiting.push_back(std::move(picture));
            }
            changed.notify_all();
        }
    }
    void Take(ID3D11Device *device, ID3D11DeviceContext *context, IDXGISwapChain *chain, uint64_t frame, double now)
    {
        ComPtr<ID3D11Texture2D> source;
        Check(chain->GetBuffer(0, IID_PPV_ARGS(&source)), "Reaching the frame");
        D3D11_TEXTURE2D_DESC desc{};
        source->GetDesc(&desc);
        PixelFormat(desc.Format);
        if (desc.SampleDesc.Count > 1)
        {
            auto single = desc;
            single.SampleDesc = {1, 0};
            single.BindFlags = D3D11_BIND_RENDER_TARGET;
            single.MiscFlags = 0;
            ComPtr<ID3D11Texture2D> resolved;
            Check(device->CreateTexture2D(&single, nullptr, &resolved), "Resolving the frame");
            context->ResolveSubresource(resolved.Get(), 0, source.Get(), 0, desc.Format);
            source = resolved;
        }
        desc.SampleDesc = {1, 0};
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = desc.MiscFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        Copy copy;
        copy.desc = desc;
        while (!spare.empty() && !copy.texture)
        {
            D3D11_TEXTURE2D_DESC old{};
            spare.back()->GetDesc(&old);
            if (old.Width == desc.Width && old.Height == desc.Height && old.Format == desc.Format)
                copy.texture = std::move(spare.back());
            spare.pop_back();
        }
        if (!copy.texture)
            Check(device->CreateTexture2D(&desc, nullptr, &copy.texture), "Memory for the frame");
        context->CopyResource(copy.texture.Get(), source.Get());
        wchar_t name[32];
        swprintf_s(name, L"%06zu.png", shots.size() + 1);
        if (shots.empty())
            first = now;
        copy.shot = shots.size();
        shots.push_back({name, frame, now - first, Clock(), desc.Width, desc.Height});
        copies.push_back(std::move(copy));
    }
    // Waits for the encoders, makes the sheet and writes screenshots.json last: that file means the series is complete.
    void End()
    {
        {
            std::lock_guard lock(mutex);
            ended = true;
        }
        changed.notify_all();
        workers.clear();
        std::wstring sheet;
        if (order.sheet && error.empty() && !shots.empty())
            try
            {
                std::vector<fs::path> files;
                std::vector<std::wstring> labels;
                for (const auto &shot : shots)
                {
                    files.push_back(order.folder / shot.file);
                    wchar_t label[96];
                    swprintf_s(label, L"%zu   %.2f s   frame %llu", files.size(), shot.ms / 1000,
                               (unsigned long long)shot.frame);
                    labels.push_back(label);
                }
                sheet = L"contact-sheet.png";
                ContactSheet(files, labels, order.folder / sheet, order.columns, order.tileWidth);
            }
            catch (const std::exception &e)
            {
                sheet.clear();
                Fail(e.what());
            }
        rapidjson::StringBuffer text;
        rapidjson::Writer<rapidjson::StringBuffer> w(text);
        w.StartObject();
        w.Key("format");
        w.String("resource-screenshots-v1");
        w.Key("error");
        w.String(error.c_str());
        w.Key("sheet");
        w.String(Utf8(sheet).c_str());
        w.Key("shots");
        w.StartArray();
        for (const auto &shot : shots)
        {
            w.StartObject();
            w.Key("file");
            w.String(Utf8(shot.file).c_str());
            w.Key("frame");
            w.Uint64(shot.frame);
            w.Key("ms");
            w.Double(shot.ms);
            w.Key("time");
            w.Double(shot.time);
            w.Key("width");
            w.Uint(shot.width);
            w.Key("height");
            w.Uint(shot.height);
            w.EndObject();
        }
        w.EndArray();
        w.EndObject();
        const auto part = order.folder / "screenshots.json.part";
        std::ofstream(part, std::ios::binary) << text.GetString() << '\n';
        std::error_code failed;
        fs::rename(part, order.folder / "screenshots.json", failed);
        running = false;
    }

  public:
    std::atomic<unsigned> taken{};
    std::atomic<bool> busy{};
    const fs::path &Folder() const { return order.folder; }
    unsigned Count() const { return order.count; }
    void Start(const Order &wanted)
    {
        if (busy)
            throw std::runtime_error("A series of screenshots is still running");
        if (ending.joinable())
            ending.join();
        order = wanted;
        fs::create_directories(order.folder);
        shots.clear();
        copies.clear();
        spare.clear();
        waiting.clear();
        error.clear();
        encoding = 0;
        taken = 0;
        ended = false;
        running = busy = true;
        const unsigned threads = std::min(order.count, std::max(2u, std::thread::hardware_concurrency()) - 1);
        for (unsigned i = 0; i < threads; ++i)
            workers.emplace_back([this] { Encode(); });
    }
    void Stop() { order.count = unsigned(shots.size()); }
    // Called for each frame, before the game shows it.
    void Frame(ID3D11Device *device, ID3D11DeviceContext *context, IDXGISwapChain *chain, uint64_t frame)
    {
        if (!busy || !running || ended)
            return;
        bool done = false;
        try
        {
            const double now = Now();
            if (shots.size() < order.count && (shots.empty() || now - first >= order.intervalMs * double(shots.size())))
                Take(device, context, chain, frame, now);
            Read(context, false);
            taken = unsigned(shots.size());
            done = shots.size() >= order.count && copies.empty();
        }
        catch (const std::exception &e)
        {
            Fail(e.what());
            copies.clear();
            done = true;
        }
        if (!done)
            return;
        ended = true;
        ending = std::jthread([this] {
            End();
            busy = false;
        });
    }
};
inline Order ReadOrder(const std::string &text)
{
    rapidjson::Document d;
    d.Parse(text.c_str());
    if (!d.IsObject())
        throw std::runtime_error("The screenshot request is not readable");
    Order order;
    // A value of the wrong kind is an error, never quietly the default.
    auto number = [&](const char *key, double value) {
        if (!d.HasMember(key))
            return value;
        if (!d[key].IsNumber() || d[key].GetDouble() < 0)
            throw std::runtime_error(std::string("The screenshot request has no usable number for ") + key);
        return d[key].GetDouble();
    };
    order.count = std::max(1u, unsigned(number("count", order.count)));
    order.columns = unsigned(number("columns", order.columns));
    order.tileWidth = std::max(1u, unsigned(number("tileWidth", order.tileWidth)));
    order.intervalMs = number("intervalMs", 0);
    order.sheet = d.HasMember("sheet") && d["sheet"].IsBool() && d["sheet"].GetBool();
    if (d.HasMember("folder") && d["folder"].IsString())
        order.folder = Wide(d["folder"].GetString());
    return order;
}
}
