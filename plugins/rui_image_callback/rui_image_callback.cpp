#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cmath>
#include <cstring>

using Callback = void (*)(void *, void *, void *, char *);
using ResolveImage = std::uint32_t (*)(void *, const char *);
using HideWidget = void (*)(void *);
using ExecuteTransforms = void (*)(void *, int);

struct Binding
{
    unsigned offset;
    const char *key;
};

static const Binding images[] = {RUI_IMAGE_BINDINGS};

RUI_CALLBACK_OWNER

static CallbackOwner mainOwner, hiddenOwner;

static Callback original(CallbackOwner &owner, const char *exportName)
{
    return reinterpret_cast<Callback>(owner.find(RUI_DONOR_MODULE, exportName));
}

template <class T> static void store(char *values, unsigned offset, T value)
{
    std::memcpy(values + offset, &value, sizeof(value));
}

template <class T> static T load(const void *values, unsigned offset)
{
    T value;
    std::memcpy(&value, static_cast<const char *>(values) + offset, sizeof(value));
    return value;
}

RUI_RUNTIME

extern "C" __declspec(dllexport) void RUI_EXPORT_NAME(void *api, void *globals, void *instance, char *values)
{
    if (!api || !instance || !values)
        return;

    const auto utilities = static_cast<void *const *>(api);
    const auto donor = original(mainOwner, RUI_DONOR_MAIN);
    if (!donor)
    {
        reinterpret_cast<HideWidget>(utilities[1])(instance);
        return;
    }

    const auto resolve = reinterpret_cast<ResolveImage>(utilities[0x90 / sizeof(void *)]);
    RUI_DYNAMIC_CONSTANTS
    bool resolved = false;
    for (const auto &image : images)
    {
        const auto handle = resolve(instance, image.key);
        store(values, image.offset, handle);
        resolved |= handle != UINT32_MAX;
    }
    store(values, RUI_ALPHA_OFFSET, resolved ? RUI_OPACITY : 0.0f);
    RUI_MOTION_BEFORE
    donor(api, globals, instance, values);
    RUI_MOTION_AFTER
}

extern "C" __declspec(dllexport) void RUI_EXPORT_NAME__hidden(void *api, void *globals, void *instance, char *values)
{
    if (const auto donor = original(hiddenOwner, RUI_DONOR_HIDDEN))
        donor(api, globals, instance, values);
}
