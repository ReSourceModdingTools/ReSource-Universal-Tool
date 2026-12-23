#pragma once

#include <cstdint>
#include <cstring>

#ifndef RUI_NATIVE_VERSION
#define RUI_NATIVE_VERSION 39
#endif

namespace rui_s3
{
struct Callback
{
    void **api;
    void *globals;
    void *instance;
    unsigned char *data;

    template <class T> T read(unsigned offset) const
    {
        T value{};
        std::memcpy(&value, data + offset, sizeof value);
        return value;
    }

    template <class T> void write(unsigned offset, T value) const { std::memcpy(data + offset, &value, sizeof value); }

    std::uint32_t image(const char *key) const
    {
        using Resolve = std::uint32_t (*)(void *, const char *);
        constexpr unsigned slot = RUI_NATIVE_VERSION == 30 ? 0x78 : 0x90;
        return reinterpret_cast<Resolve>(api[slot / sizeof(void *)])(instance, key);
    }

    void transforms(int endByte) const
    {
        using Transform = void (*)(void *, int);
        if (endByte > 0)
            reinterpret_cast<Transform>(api[0x30 / sizeof(void *)])(instance, endByte);
    }

    void hide() const
    {
        using Hide = void (*)(void *);
        reinterpret_cast<Hide>(api[0x08 / sizeof(void *)])(instance);
    }

    float sample_scalar_curve(int index, float time) const
    {
        using Sample = float (*)(void *, int, float);
        constexpr unsigned slot = RUI_NATIVE_VERSION == 30 ? 0x88 : 0xa0;
        return reinterpret_cast<Sample>(api[slot / sizeof(void *)])(instance, index, time);
    }

#if RUI_NATIVE_VERSION != 30
    void render_target(unsigned offset, std::uint32_t slot) const { write(offset, slot < 10 ? slot : 0xffffffffu); }
#endif
};

inline constexpr std::uint32_t invalid_image = 0xffffffffu;
}

#define RUI_CALLBACK_PARAMETERS void *api, void *globals, void *instance, unsigned char *data
#define RUI_VISIBLE extern "C" __declspec(dllexport) void RUI_WIDGET_EXPORT(RUI_CALLBACK_PARAMETERS)
#define RUI_HIDDEN extern "C" __declspec(dllexport) void RUI_WIDGET_HIDDEN_EXPORT(RUI_CALLBACK_PARAMETERS)
#define RUI_CONTEXT                                                                                                    \
    rui_s3::Callback                                                                                                   \
    {                                                                                                                  \
        static_cast<void **>(api), globals, instance, data                                                             \
    }
