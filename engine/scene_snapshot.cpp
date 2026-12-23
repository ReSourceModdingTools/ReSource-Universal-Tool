#include "engine/scene_view.hpp"
#include <wincodec.h>
#include <wrl/client.h>
#include <limits>
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "ole32.lib")
namespace rsr
{
namespace
{
void check_snapshot(HRESULT code, const char *operation)
{
    if (FAILED(code))
        throw Error(std::string(operation) + " (HRESULT " + std::to_string(static_cast<unsigned long>(code)) + ")");
}
}
// Small original WIC boundary. Pixels come from the existing Alpha-derived scene
// renderer and its explicit readback; no screenshot re-render or alpha inference.
void save_preview_png(const SceneReadback &image, const fs::path &path)
{
    if (!image.width || !image.height || uint64_t(image.width) * image.height * 4 != image.rgba.size() ||
        image.rgba.size() > std::numeric_limits<UINT>::max() || image.width > std::numeric_limits<UINT>::max() / 4)
        throw Error("PNG snapshot dimensions/pixel size are invalid");
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        check_snapshot(apartment, "Cannot initialize PNG encoder COM apartment");
    struct Apartment
    {
        bool owned;
        ~Apartment()
        {
            if (owned)
                CoUninitialize();
        }
    } guard{SUCCEEDED(apartment)};
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;
    check_snapshot(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)),
                   "Cannot create PNG encoder factory");
    ComPtr<IWICStream> stream;
    check_snapshot(factory->CreateStream(&stream), "Cannot create PNG output stream");
    check_snapshot(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE), "Cannot open PNG output path");
    ComPtr<IWICBitmapEncoder> encoder;
    check_snapshot(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder), "Cannot create PNG encoder");
    check_snapshot(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "Cannot initialize PNG encoder");
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> properties;
    check_snapshot(encoder->CreateNewFrame(&frame, &properties), "Cannot create PNG frame");
    check_snapshot(frame->Initialize(properties.Get()), "Cannot initialize PNG frame");
    check_snapshot(frame->SetSize(image.width, image.height), "Cannot set PNG dimensions");
    check_snapshot(frame->SetResolution(96, 96), "Cannot set PNG resolution");
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppRGBA;
    check_snapshot(frame->SetPixelFormat(&format), "Cannot select PNG pixel format");
    Bytes converted;
    auto *pixels = const_cast<BYTE *>(image.rgba.data());
    if (IsEqualGUID(format, GUID_WICPixelFormat32bppBGRA))
    {
        converted = image.rgba;
        for (size_t i = 0; i < converted.size(); i += 4)
            std::swap(converted[i], converted[i + 2]);
        pixels = converted.data();
    }
    else if (!IsEqualGUID(format, GUID_WICPixelFormat32bppRGBA))
        throw Error("PNG encoder did not accept lossless RGBA/BGRA input");
    check_snapshot(frame->WritePixels(image.height, image.width * 4, UINT(image.rgba.size()), pixels),
                   "Cannot write PNG pixels");
    check_snapshot(frame->Commit(), "Cannot commit PNG frame");
    check_snapshot(encoder->Commit(), "Cannot commit PNG file");
}
void save_scene_preview_png(HWND view, const fs::path &path)
{
    save_preview_png(read_scene_view(view), path);
}
}
