#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <span>
namespace rsr
{
HWND create_texture_view(HWND parent, int controlid);
void set_texture_view(HWND view, std::span<const std::uint8_t> dds);
struct TextureViewSelection
{
    unsigned width = 0, height = 0, layers = 0, mips = 0, layer = 0, mip = 0;
    bool cube = false, volume = false;
    unsigned depth = 1;
};
TextureViewSelection texture_view_selection(HWND view);
void set_texture_layer(HWND view, unsigned layer);
void set_texture_mip(HWND view, unsigned mip);
void clear_texture_view(HWND view);
void set_texture_background(HWND view, COLORREF color);
}
