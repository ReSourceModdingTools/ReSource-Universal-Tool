#include "cloak_look.h"
#include "plugin_report.h"

#include "../../../foundation/plugin_mods.hpp"

#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <iterator>
#include <memory>
#include <vector>

// The engine asks a callback for the cloak factor of each cloaked draw and hands it to the 1 mask program that all its
// cloak materials share. A marked draw gets Mark added. The mask program of the mod (RePort's source_cloak.py) reads
// that mark, and passes every other draw on as the engine's own does.
namespace resource::materials::native
{
namespace
{
constexpr float Mark = 2.0f;
constexpr wchar_t MaskFile[] = L"resource_cloak_mask.dxbc";
constexpr std::uintptr_t FactorCallbackRva = 0x171bc70;
constexpr std::uintptr_t FactorFunctionRva = 0x5b9cf0;
constexpr std::uintptr_t MaterialSetRvas[] = {0x27edd8f0, 0x27edd8f8}; // plain and with extra bone weights
constexpr std::size_t MaterialsPerSet = 10;
constexpr std::uintptr_t EntityTableRva = 0x1f33f58;
constexpr std::size_t MaterialShaderSet = 0x58, ShaderSetPixel = 0x38, ShaderVariants = 0x10;
constexpr std::size_t RenderableOffset = 0x10, EntityHandle = 0x08, MoveParent = 0x118, OwnerFunction = 0x1b0;

using Factor = float (*)(char *renderable);
using Handles = std::vector<std::uint32_t>;
using Microsoft::WRL::ComPtr;

std::atomic<std::shared_ptr<const Handles>> marked;
std::atomic<Factor> engineFactor{};
// Both stay alive with the plugin: a draw in flight can still use either.
ComPtr<ID3D11PixelShader> engineMask, ownMask;
ID3D11PixelShader **maskPlace{};

char *Image()
{
    return reinterpret_cast<char *>(GetModuleHandleW(nullptr));
}

template <typename T> T &At(void *base, std::size_t offset)
{
    return *reinterpret_cast<T *>(static_cast<char *>(base) + offset);
}

// The next entity of the walk with which the engine finds the entity whose cloak a draw shows.
char *Carrier(char *entity)
{
    struct Slot
    {
        char *entity;
        std::uint32_t serial, unused[5];
    };
    static_assert(sizeof(Slot) == 32);
    if (const auto parent = At<std::uint32_t>(entity, MoveParent); parent != UINT32_MAX)
    {
        const auto &slot = reinterpret_cast<const Slot *>(Image() + EntityTableRva)[parent & 0xffff];
        if (slot.serial == parent >> 16 && slot.entity)
            return slot.entity;
    }
    using Owner = char *(*)(char *);
    return At<Owner>(At<void *>(entity, 0), OwnerFunction)(entity);
}

bool IsMarked(char *entity, const Handles &handles)
{
    for (; entity; entity = Carrier(entity))
        if (std::ranges::find(handles, At<std::uint32_t>(entity, EntityHandle)) != handles.end())
            return true;
    return false;
}

float MarkedFactor(char *renderable)
{
    const float factor = engineFactor.load()(renderable);
    // The engine's walk ended at a cloaked entity, so the same walk ends here as well.
    const auto handles = factor > 0 && renderable ? marked.load() : nullptr;
    return handles && !handles->empty() && IsMarked(renderable - RenderableOffset, *handles) ? factor + Mark : factor;
}

bool Fail(const char *reason)
{
    plugin_output::event("cloak_look_failed", {}, reason);
    return false;
}

std::vector<char> MaskProgram()
{
    wchar_t executable[32768]{};
    const auto size = GetModuleFileNameW(nullptr, executable, 32768);
    if (!size || size >= 32768)
        return {};
    for (const auto &root : modfiles::findRoots(std::filesystem::path(executable).parent_path(), {}, [](const auto &) {}))
        if (std::ifstream file(root.path / MaskFile, std::ios::binary); file)
            return {std::istreambuf_iterator<char>(file), {}};
    return {};
}

// Where the engine keeps the mask program that every cloak material uses, or null when they do not share 1.
ID3D11PixelShader **FindMask()
{
    void *shader = nullptr;
    for (const auto rva : MaterialSetRvas)
    {
        void **const materials = At<void **>(Image(), rva);
        for (std::size_t i = 0; materials && i < MaterialsPerSet; ++i)
        {
            if (!materials[i])
                continue; // a set has a place for every shader type, also for those that it does not use
            void *const set = At<void *>(materials[i], MaterialShaderSet);
            void *const pixel = set ? At<void *>(set, ShaderSetPixel) : nullptr;
            if (!pixel || (shader && shader != pixel))
                return nullptr;
            shader = pixel;
        }
    }
    void *const variants = shader ? At<void *>(shader, ShaderVariants) : nullptr;
    if (!variants)
        return nullptr;
    auto **const place = static_cast<ID3D11PixelShader **>(variants);
    HMODULE owner{};
    // A program of Direct3D has its functions there.
    if (!*place || !GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                       At<LPCWSTR>(*place, 0), &owner) || owner == GetModuleHandleW(nullptr))
        return nullptr;
    return place;
}

void Swap(ID3D11PixelShader **place, ID3D11PixelShader *shader)
{
    InterlockedExchangePointer(reinterpret_cast<void *volatile *>(place), shader);
}

bool Install()
{
    __try
    {
        return [] {
            auto &callback = At<Factor>(Image(), FactorCallbackRva);
            ID3D11PixelShader **const place = FindMask();
            if (!place)
                return Fail("The cloak materials do not share 1 loaded pixel shader\n");
            if (*place != ownMask.Get())
            {
                if (!ownMask)
                {
                    const auto program = MaskProgram();
                    ComPtr<ID3D11Device> device;
                    (*place)->GetDevice(&device);
                    if (program.empty())
                        return Fail("No enabled mod brings resource_cloak_mask.dxbc\n");
                    if (!device ||
                        FAILED(device->CreatePixelShader(program.data(), program.size(), nullptr, &ownMask)))
                        return Fail("Direct3D refused resource_cloak_mask.dxbc\n");
                }
                engineMask = *place;
                maskPlace = place;
                Swap(place, ownMask.Get());
                plugin_output::hook_set("cloak_mask", place, "patch");
            }
            if (callback != &MarkedFactor)
            {
                if (callback != reinterpret_cast<Factor>(Image() + FactorFunctionRva))
                    return Fail("The cloak factor callback is not the engine's own\n");
                engineFactor.store(callback);
                callback = &MarkedFactor;
                plugin_output::hook_set("cloak_factor", &callback, "callback");
            }
            return true;
        }();
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return Fail("The cloak materials of this client could not be read\n");
    }
}
} // namespace

bool SetCloakLook(std::uint32_t entityHandle, bool on) noexcept
{
    try
    {
        if (on && !Install())
            return false;
        const auto old = marked.load();
        auto handles = old ? std::make_shared<Handles>(*old) : std::make_shared<Handles>();
        std::erase(*handles, entityHandle);
        if (on)
            handles->push_back(entityHandle);
        marked.store(std::move(handles));
        return true;
    }
    catch (...)
    {
        return false;
    }
}

void ClearCloakLooks() noexcept
{
    marked.store(nullptr);
}

void RemoveCloakLook() noexcept
{
    ClearCloakLooks();
    if (auto &callback = At<Factor>(Image(), FactorCallbackRva); callback == &MarkedFactor)
        callback = engineFactor.load();
    if (maskPlace && FindMask() == maskPlace && *maskPlace == ownMask.Get())
        Swap(maskPlace, engineMask.Get());
    maskPlace = nullptr;
}
}
