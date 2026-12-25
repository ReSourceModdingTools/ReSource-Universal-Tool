#include "ordinary_native_probe.h"

#include "ordinary_queue_ownership.h"
#include "material_contract_packets.h"
#include "material_model_aliases.h"

#include <detours.h>
#include <intrin.h>
#include <TlHelp32.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <random>
#include <vector>

namespace resource::materials::native
{
namespace
{

using QueueExecutor = void (*)(void *);
using Add = void *(*)(QueueExecutor, std::size_t, std::size_t);
using Advance = int (*)(std::size_t);
using DrawModel = int (*)(void *, void *, const void *);
using DrawStudio = void (*)(void *, void *, const void *, void *, unsigned);
using Setup = int (*)(void *, std::uint64_t, std::uint64_t, void *);
using FindPakAsset = const void *(*)(std::uint64_t);
using DrawIndexed = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, INT);
using Draw = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT);
using FastModels = void (*)(int, const void *, void *, unsigned, bool);
using DrawIndexedInstanced = void(STDMETHODCALLTYPE *)(ID3D11DeviceContext *, UINT, UINT, UINT, INT, UINT);

constexpr std::uint32_t ModelRva = 0x72ab00;
constexpr std::uint32_t StudioRva = 0x457e90;
constexpr std::uint32_t SetupRva = 0x3b3a50;
constexpr std::uint32_t AddGlobalRva = 0xc1df318;
constexpr std::uint32_t AdvanceGlobalRva = 0xc1df328;
constexpr std::uint32_t ImmediateGlobalRva = 0xd3f7f10;
constexpr std::uint32_t FindAssetGlobalRva = 0xd40b9d0;
constexpr std::uint32_t FindAssetRva = 0x442170;
constexpr std::uint32_t FastExecutorRva = 0x458b70;
constexpr std::uint32_t FastModelsRva = 0x40e280;
constexpr std::uint32_t FastSetupReturn = 0x40ed89;
// Call sites verified at startup; returns are the call address plus the call length.
constexpr std::uint32_t FastInstancedCall = 0x40f060;
constexpr std::uint32_t FastInstancedReturn = FastInstancedCall + 6;
constexpr std::uint32_t FastIndexedCall = 0x40f3d8;
constexpr std::uint32_t FastIndexedReturn = FastIndexedCall + 3;
struct Contract
{
    std::uint64_t model;
    std::uint64_t material;
    std::uint64_t shaderSet;
    std::uint64_t pixelAsset;
    std::uint32_t writeMask;
    OrdinaryMaterial::Packet packet{};
    std::uint64_t colorPassGuid{};
};
const std::vector<Contract> Contracts = [] {
    std::vector<Contract> contracts
    {
        Contract{DemoModel, DemoMaterial, 0x8220755b9eeb3442, 0xf2d12f821ef749db, PropertyMask(Property::Opacity)},
            Contract{DamageArrowModel, DamageArrowMaterial, 0xfe6d7af1a102c511, 0x6d933a60d89910a5,
                     PropertyMask(Property::Opacity) | PropertyMask(Property::Tint)},
            Contract{SonarModel,
                     SonarMaterial,
                     0x932ffd1db4623101,
                     0x2cd9ce6e25037f1a,
                     PropertyMask(Property::Tint),
                     OrdinaryMaterial::Packet::SonarTint,
                     0x008a1a7951ad53ba},
            Contract{BeaconModel,
                     BeaconMaterial,
                     0x8a6779a8437c5307,
                     0x93faf6fde5a6490b,
                     PropertyMask(Property::Cooling) | PropertyMask(Property::StartTime),
                     OrdinaryMaterial::Packet::BeaconPhase},
            Contract{CompassModel,
                     CompassMaterial,
                     0xcd0f78c8ab2cbf16,
                     0x1c29702c5ac0107d,
                     PropertyMask(Property::Translation),
                     OrdinaryMaterial::Packet::ScriptUV},
            Contract{WedgeModel,
                     WedgeMaterial,
                     0xac5783f6c7d7e39c,
                     0x50b75587c16e4be8,
                     PropertyMask(Property::Scale),
                     OrdinaryMaterial::Packet::ScriptUV},
            Contract{DefenderChargeModel, DefenderChargeMaterial, 0x168f6f896d50923f, 0xf173e0f54a327848,
                     PropertyMask(Property::Opacity)},
            Contract{RailgunChargeModel, RailgunChargeMaterial, 0x3c22413ba462d71b, 0x16a74707bf1b8297,
                     PropertyMask(Property::Opacity)},
#ifdef RESOURCE_MONITOR_SOLID_PROBE
            Contract{CameraMonitorModel,
                     CameraMonitorMaterial,
                     0xb3cfc5a4d85da97e,
                     0x8f22f1778a064051,
#else
            Contract{CameraMonitorModel,
                     CameraMonitorMaterial,
                     0x4ba9a160bbda5c84,
                     0x5f866e9a41d3a3df,
#endif
                     PropertyMask(Property::CameraSlot),
                     OrdinaryMaterial::Packet::CameraMonitor},
    };
    for (const auto &alias : resource::materials::models::Catalog())
    {
        for (const auto &base : contracts)
        {
            // 1 contract per material. The model a mod gives it has a name of its own.
            if (base.material != alias.material)
                continue;
            auto copy = base;
            copy.model = alias.model;
            copy.shaderSet = alias.shaderSet;
            copy.pixelAsset = alias.pixel;
            contracts.push_back(copy);
            break;
        }
    }
    return contracts;
}();

std::size_t ContractIndex(std::uint64_t model) noexcept
{
    for (std::size_t index = 0; index < Contracts.size(); ++index)
        if (Contracts[index].model == model)
            return index;
    return Contracts.size();
}
constexpr std::uint32_t StudioReturnA = 0x72b07c;
constexpr std::uint32_t StudioReturnB = 0x72b114;
constexpr std::size_t AlignmentMask = 15;

Config config;
std::uintptr_t imageBase;
ID3D11DeviceContext *immediate;
DrawModel stockModel;
DrawStudio stockStudio;
Setup stockSetup;
QueueExecutor stockExecutor;
Add stockAdd;
Advance stockAdvance;
DrawIndexed stockDrawIndexed;
Draw stockDraw;
QueueExecutor stockFastExecutor;
FastModels stockFastModels;
DrawIndexedInstanced stockDrawIndexedInstanced;

std::atomic<bool> started;
std::mutex startupLock;
std::mutex programLock;
struct ProgramEvidence
{
    Microsoft::WRL::ComPtr<ID3D11PixelShader> program;
    const void *shaderSet{};
    const void *pixelAsset{};
};
struct ProgramState
{
    std::vector<ProgramEvidence> observed;
    std::uint64_t session{};
    Microsoft::WRL::ComPtr<ID3D11PixelShader> armed;
    const void *armedSet{};
    const void *armedPixel{};
};
// One state per contract, including catalog aliases; indexed by ContractIndex.
std::vector<ProgramState> programs(Contracts.size());

// Callers hold programLock.
ProgramState &SessionPrograms(std::size_t index, std::uint64_t session) noexcept
{
    auto &state = programs[index];
    if (state.session != session)
    {
        state = {};
        state.session = session;
    }
    return state;
}

void RememberProgram(ProgramState &state, ProgramEvidence evidence) noexcept
{
    for (const auto &entry : state.observed)
        if (entry.program.Get() == evidence.program.Get() && entry.shaderSet == evidence.shaderSet &&
            entry.pixelAsset == evidence.pixelAsset)
            return;
    try
    {
        state.observed.push_back(std::move(evidence));
    }
    catch (...)
    {
    }
}

bool ProgramArmed(std::size_t index, std::uint64_t session, const ProgramEvidence &evidence) noexcept
{
    std::lock_guard guard(programLock);
    const auto &state = programs[index];
    return state.session == session && state.armed && state.armed.Get() == evidence.program.Get() &&
           state.armedSet == evidence.shaderSet && state.armedPixel == evidence.pixelAsset;
}
std::atomic<const void *> sonarShaderSet;
std::atomic<const void *> monitorShaderSet;
std::atomic<std::uint64_t> sonarPackTicks;
std::atomic<std::uint64_t> sonarBindTicks;
std::atomic<std::uint32_t> monitorDrawSite;
std::atomic<std::uint64_t> generation{1};
OrdinaryQueueOwnership ownership;

struct Producer
{
    const void *renderable{};
    const void *modelHeader{};
    DrawLease owner;
    std::shared_ptr<const Snapshot> snapshot;
    void *queue{};
    QueueCommandIdentity identity;
    std::uint64_t trackedModel{};
};
thread_local Producer *activeProducer;
thread_local std::unique_ptr<OrdinaryDrawAdapter> adapter;
thread_local const DrawLease *replayOwner;
thread_local const void *selectedShaderSet;
thread_local const void *selectedPixelAsset;

struct FastDescriptors
{
    const char *data{};
    std::uint32_t count{};
    std::uint32_t rowStride{};
};

class MeasureTicks
{
  public:
    explicit MeasureTicks(std::atomic<std::uint64_t> &total) noexcept : total_(total)
    {
        QueryPerformanceCounter(&start_);
    }
    ~MeasureTicks()
    {
        LARGE_INTEGER end{};
        if (QueryPerformanceCounter(&end) && start_.QuadPart && end.QuadPart >= start_.QuadPart)
            total_.fetch_add(static_cast<std::uint64_t>(end.QuadPart - start_.QuadPart), std::memory_order_relaxed);
    }

  private:
    std::atomic<std::uint64_t> &total_;
    LARGE_INTEGER start_{};
};

struct FastReplay
{
    void *queue;
    std::optional<FastDescriptors> descriptors;
};

struct FastDraw
{
    int count;
    const void *rows;
    bool attempted{};
    DrawLease lease;
    std::optional<BatchedSonarTint> inputs;
    bool cameraAttempted{};
    DrawLease cameraLease;
    std::optional<unsigned> cameraSlot;
    std::uint64_t programModel{};
    ProgramEvidence program;
};

thread_local FastReplay *fastReplay;
thread_local FastDraw *fastDraw;
thread_local resource_heat::RowBindingCache sonarBindingCache;
thread_local std::uint64_t sonarCacheSession;

class Handles
{
  public:
    Handles() = default;
    Handles(const Handles &) = delete;
    Handles &operator=(const Handles &) = delete;
    ~Handles()
    {
        for (auto handle : values)
            CloseHandle(handle);
    }
    // Takes ownership even when storing the handle fails.
    void Adopt(HANDLE handle)
    {
        try
        {
            values.push_back(handle);
        }
        catch (...)
        {
            CloseHandle(handle);
            throw;
        }
    }
    std::vector<HANDLE> values;
};

template <typename T> T Read(const void *address, std::size_t offset = 0) noexcept
{
    T value{};
    std::memcpy(&value, static_cast<const char *>(address) + offset, sizeof(T));
    return value;
}

bool ReadLiveField(const void *address, std::size_t offset, void *output, std::size_t bytes) noexcept
{
    const auto base = reinterpret_cast<std::uintptr_t>(address);
    if (!base || base > (std::numeric_limits<std::uintptr_t>::max)() - offset)
        return false;
    __try
    {
        std::memcpy(output, reinterpret_cast<const void *>(base + offset), bytes);
        return true;
    }
    __except (GetExceptionCode() == EXCEPTION_ACCESS_VIOLATION ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH)
    {
        return false;
    }
}

Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> ResolveCameraFeed(ID3D11DeviceContext *context, unsigned slot) noexcept
{
    if (!context || context != immediate || slot >= 3)
        return {};
    // Stock moving-PIP texture array, CTexture frame list and renderer row table.
    const auto at = [](std::uintptr_t rva) {
        return reinterpret_cast<const void *>(imageBase + rva);
    };
    const void *texture = nullptr;
    const void *handles = nullptr;
    std::uintptr_t vtable = 0;
    std::uint16_t frames = 0;
    std::int16_t handle = 0, base = 0;
    const void *blocks = nullptr;
    std::uint32_t blockCount = 0;
    if (!ReadLiveField(at(0x235a7540), slot * sizeof(texture), &texture, sizeof(texture)) ||
        !ReadLiveField(texture, 0, &vtable, sizeof(vtable)) || vtable != imageBase + 0x135c9a0 ||
        !ReadLiveField(texture, 0x38, &frames, sizeof(frames)) || !frames ||
        !ReadLiveField(texture, 0x48, &handles, sizeof(handles)) ||
        !ReadLiveField(handles, 0, &handle, sizeof(handle)) || !handle ||
        !ReadLiveField(at(0x1322f68), 0, &base, sizeof(base)) ||
        !ReadLiveField(at(0x27200564), 0, &blockCount, sizeof(blockCount)) ||
        !ReadLiveField(at(0x27200588), 0, &blocks, sizeof(blocks)))
        return {};
    const int index = static_cast<int>(handle) - base;
    if (index < 0 || static_cast<unsigned>(index >> 7) >= blockCount)
        return {};
    const void *block = nullptr;
    if (!ReadLiveField(blocks, (index >> 7) * sizeof(block), &block, sizeof(block)))
        return {};
    const auto row = static_cast<std::size_t>(index & 127) * 0x58;
    const void *views = nullptr;
    std::uint16_t viewArray = 0;
    if (!ReadLiveField(block, row + 0x18, &views, sizeof(views)) ||
        !ReadLiveField(block, row + 0x50, &viewArray, sizeof(viewArray)))
        return {};
    if (viewArray && !ReadLiveField(views, 0, &views, sizeof(views)))
        return {};
    auto *view = static_cast<ID3D11ShaderResourceView *>(const_cast<void *>(views));
    if (!view)
        return {};

    D3D11_SHADER_RESOURCE_VIEW_DESC description{};
    view->GetDesc(&description);
    if (description.ViewDimension != D3D11_SRV_DIMENSION_TEXTURE2D)
        return {};
    Microsoft::WRL::ComPtr<ID3D11Resource> source;
    view->GetResource(&source);
    if (!source)
        return {};
    // Avoid sampling a camera texture when the stock camera renders into it.
    ID3D11RenderTargetView *targets[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT]{};
    context->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, targets, nullptr);
    bool writesSource = false;
    for (auto *target : targets)
    {
        if (!target)
            continue;
        Microsoft::WRL::ComPtr<ID3D11Resource> output;
        target->GetResource(&output);
        writesSource |= output.Get() == source.Get();
        target->Release();
    }
    return writesSource ? Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>{}
                        : Microsoft::WRL::ComPtr<ID3D11ShaderResourceView>{view};
}

bool Access(const void *address, std::size_t bytes, bool executable = false) noexcept
{
    MEMORY_BASIC_INFORMATION page{};
    if (!address || VirtualQuery(address, &page, sizeof(page)) != sizeof(page) || page.State != MEM_COMMIT ||
        (page.Protect & (PAGE_GUARD | PAGE_NOACCESS)))
        return false;
    if (executable &&
        !(page.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    auto start = reinterpret_cast<std::uintptr_t>(address);
    auto pageStart = reinterpret_cast<std::uintptr_t>(page.BaseAddress);
    return bytes <= page.RegionSize && start - pageStart <= page.RegionSize - bytes;
}

template <std::size_t Count> bool SiteHas(std::uint32_t rva, const std::uint8_t (&expected)[Count]) noexcept
{
    const auto site = reinterpret_cast<const void *>(imageBase + rva);
    return Access(site, Count, true) && std::memcmp(site, expected, Count) == 0;
}

std::uint32_t Relative(const void *address) noexcept
{
    const auto offset = reinterpret_cast<std::uintptr_t>(address) - imageBase;
    return offset <= (std::numeric_limits<std::uint32_t>::max)() ? static_cast<std::uint32_t>(offset) : 0;
}

struct CommandAt
{
    const void *storage;
    const void *record;
};

CommandAt LocateCommand(const void *queue, bool replay) noexcept
{
    if (!Access(queue, 0x18))
        return {};
    const auto storage = Read<std::uintptr_t>(queue, 8);
    const auto offset = Read<std::uint32_t>(queue, replay ? 0x14 : 0x10);
    if (!storage || offset > (std::numeric_limits<std::uint32_t>::max)() / 2 ||
        storage > (std::numeric_limits<std::uintptr_t>::max)() - offset - AlignmentMask)
        return {};
    const auto address = storage + offset;
    const auto aligned = (address + AlignmentMask) & ~std::uintptr_t{AlignmentMask};
    if (!replay && address != aligned)
        return {};
    const auto record = reinterpret_cast<const void *>(aligned);
    return Access(record, OrdinaryQueueOwnership::CommandBytes)
               ? CommandAt{reinterpret_cast<const void *>(storage), record}
               : CommandAt{};
}

void Notify(Event event, const DrawLease &owner, bool b13 = false, bool t127 = false) noexcept
{
    if (config.onEvent)
        config.onEvent(event, owner, b13, t127);
}

void NotifyTracked(Event event, std::uint64_t model) noexcept
{
    if (model)
    {
        DrawLease lease{};
        lease.model = model;
        Notify(event, lease);
    }
}

FastDescriptors DescribeFastRows(const void *queue) noexcept
{
    std::array<char, 0x18> queueFields;
    if (!ReadLiveField(queue, 0, queueFields.data(), queueFields.size()))
        return {};
    const auto storage = Read<const void *>(queueFields.data(), 8);
    const auto offset = Read<std::uint32_t>(queueFields.data(), 0x14);
    std::array<char, 0x178> command;
    if (!ReadLiveField(storage, offset, command.data(), command.size()))
        return {};
    const auto callback = Relative(Read<const void *>(command.data()));
    const auto count = Read<std::uint32_t>(command.data(), 0x160);
    const auto *descriptors = Read<const char *>(command.data(), 0x168);
    const auto rowStride = Read<std::uint32_t>(command.data(), 0x170);
    if ((callback != 0x453cb0 && callback != 0x454980) || !count || count > 256 || !descriptors || rowStride < 0x88 ||
        rowStride > 0x1000)
        return {};
    return {descriptors, count, rowStride};
}

bool ResolveFastRow(const FastDescriptors &descriptors, const void *prepared, std::uint64_t model, DrawLease &lease,
                    std::uint16_t &cache) noexcept
{
    constexpr std::uintptr_t SourceField = 0x20;
    const auto source = Read<std::uintptr_t>(prepared, 0x18);
    if (source < SourceField)
        return false;
    const auto address = source - SourceField;
    const void *matchedHeader = nullptr;
    bool matched = false;
    for (std::uint32_t i = 0; i < descriptors.count; ++i)
    {
        std::array<char, 0x20> descriptor;
        if (!ReadLiveField(descriptors.data, i * 0x20u, descriptor.data(), descriptor.size()))
            return false;
        const auto first = Read<std::uintptr_t>(descriptor.data(), 0x10);
        const auto rows = Read<std::uint32_t>(descriptor.data(), 0x18);
        if (!first || rows == 0 || rows > 256 || address < first)
            continue;
        const auto delta = address - first;
        if (delta >= rows * descriptors.rowStride || delta % descriptors.rowStride)
            continue;
        if (matched)
            return false;
        matched = true;
        matchedHeader = Read<const void *>(descriptor.data());
    }
    std::array<char, 0x88> row;
    if (!matchedHeader || !ReadLiveField(reinterpret_cast<const void *>(address), 0, row.data(), row.size()))
        return false;
    cache = Read<std::uint16_t>(row.data(), 0x0c);
    return cache == Read<std::uint16_t>(prepared, 0x68) &&
           config.resolveOwner(Read<const void *>(row.data(), 0x80), matchedHeader, model, lease);
}

void ReplayFast(void *queue)
{
    const bool capture = started.load(std::memory_order_acquire) &&
                         ((config.hasSonarOwners() && sonarShaderSet.load(std::memory_order_relaxed)) ||
                          (config.hasMonitorOwners() && monitorShaderSet.load(std::memory_order_relaxed)));
    if (!fastReplay && !capture)
    {
        stockFastExecutor(queue);
        return;
    }
    FastReplay replay{queue, {}};
    auto *previous = std::exchange(fastReplay, capture ? &replay : nullptr);
    stockFastExecutor(queue);
    fastReplay = previous;
}

void PackFastDraw(FastDraw &current, FastReplay &replay)
{
    const MeasureTicks measure(sonarPackTicks);
    current.attempted = true;
    const auto count = current.count;
    const auto *rows = current.rows;
    if (rows && count > 0 && count <= 256)
    {
        if (!replay.descriptors)
            replay.descriptors = DescribeFastRows(replay.queue);
        if (!replay.descriptors->count)
            return;
        const auto session = config.session();
        if (!session)
            return;
        try
        {
            std::vector<SonarInstance> owners;
            std::vector<std::uint16_t> selected;
            owners.reserve(count);
            selected.reserve(count);
            for (int i = 0; i < count; ++i)
            {
                std::array<char, 0x70> row;
                std::uint16_t cache = 0;
                if (!ReadLiveField(rows, i * 0x70u, row.data(), row.size()) ||
                    !ResolveFastRow(*replay.descriptors, row.data(), SonarModel, current.lease, cache) ||
                    current.lease.session != session)
                    return;
                owners.push_back({{SonarMaterial, current.lease.entityIndex, current.lease.entitySerial},
                                  cache,
                                  static_cast<std::uint16_t>(i)});
                selected.push_back(static_cast<std::uint16_t>(i));
            }
            NotifyTracked(Event::FastReplayOwned, SonarModel);
            const auto snapshot = config.acquireSnapshot();
            if (snapshot && session == config.session())
                current.inputs =
                    BuildBatchedSON1(*snapshot, session, SonarMaterial, current.lease.generation, owners, selected);
        }
        catch (...)
        {
            current.inputs.reset();
        }
    }
    if (current.inputs)
        Notify(Event::FastRowsPacked, current.lease);
}

void PackFastCamera(FastDraw &current, FastReplay &replay)
{
    current.cameraAttempted = true;
    if (!current.rows || current.count < 1 || current.count > 256)
        return;
    if (!replay.descriptors)
        replay.descriptors = DescribeFastRows(replay.queue);
    try
    {
        const auto snapshot = config.acquireSnapshot();
        const auto session = config.session();
        if (!snapshot || !session)
            return;
        std::optional<unsigned> selectedSlot;
        for (int i = 0; i < current.count; ++i)
        {
            std::array<char, 0x70> row;
            std::uint16_t cache = 0;
            auto &lease = current.cameraLease;
            if (!ReadLiveField(current.rows, i * 0x70u, row.data(), row.size()) ||
                !ResolveFastRow(*replay.descriptors, row.data(), CameraMonitorModel, lease, cache) ||
                lease.session != session)
            {
                NotifyTracked(Event::TrackedHeaderRejected, CameraMonitorModel);
                return;
            }
            const auto values = snapshot->Find(session, {CameraMonitorMaterial, lease.entityIndex, lease.entitySerial});
            if (!values)
                return;
            const auto slot = values->find(Property::CameraSlot);
            if (slot == values->end())
                return;
            // Script values are floats; converting a negative or non-finite value to unsigned is undefined.
            const auto value = slot->second[0];
            if (!(value >= 0.0f && value < 0x1p32f))
                return;
            const auto index = static_cast<unsigned>(value);
            // The shader samples one texture per draw, so all selected rows
            // must belong to registered owners using the same PIP slot.
            if (selectedSlot && *selectedSlot != index)
                return;
            selectedSlot = index;
        }
        current.cameraSlot = selectedSlot;
        Notify(Event::FastRowsPacked, current.cameraLease);
    }
    catch (...)
    {
        return;
    }
}

void ObserveFastModels(int count, const void *rows, void *extra, unsigned flags, bool pass)
{
    if (!fastReplay && !fastDraw)
    {
        stockFastModels(count, rows, extra, flags, pass);
        return;
    }
    FastDraw current{count, rows};
    auto *prior = std::exchange(fastDraw, fastReplay ? &current : nullptr);
    stockFastModels(count, rows, extra, flags, pass);
    fastDraw = prior;
}

void Replay(void *queue)
{
    const auto cmd = LocateCommand(queue, true);
    std::optional<QueuedOrdinaryModel> model;
    if (cmd.record && started.load(std::memory_order_acquire))
    {
        const auto opcode = Relative(Read<const void *>(cmd.record));
        model = ownership.ConsumeWrapped(cmd.storage, cmd.record, Read<const void *>(cmd.record, 0x10), opcode,
                                         config.session());
        if (model)
        {
            const auto &original = model->owner;
            DrawLease live;
            if (ContractIndex(original.model) == Contracts.size() ||
                !config.resolveOwner(original.renderable, Read<const void *>(cmd.record, 0x10), original.model, live) ||
                live.renderable != original.renderable || live.session != original.session ||
                live.generation != original.generation || live.entityIndex != original.entityIndex ||
                live.entitySerial != original.entitySerial || live.model != original.model)
                model.reset();
        }
    }
    if (!model)
    {
        Notify(Event::CommandRejected, {});
        if (adapter)
            adapter->EnterModel(nullptr, {}, {});
        stockExecutor(queue);
        if (adapter)
            adapter->LeaveModel();
        return;
    }
    if (!adapter)
    {
        adapter.reset(new (std::nothrow) OrdinaryDrawAdapter(immediate, {}, false));
    }
    if (!adapter)
    {
        stockExecutor(queue);
        return;
    }
    Notify(Event::CommandReplayed, model->owner);
    auto prior = replayOwner;
    replayOwner = &model->owner;
    adapter->EnterModel(model->owner.renderable, model->owner, std::move(model->snapshot));
    stockExecutor(queue);
    adapter->LeaveModel();
    replayOwner = prior;
}

int ObserveModel(void *self, void *modelState, const void *drawInfo)
{
    if (!activeProducer && (!started.load(std::memory_order_acquire) || !config.hasDrawOwners()))
        return stockModel(self, modelState, drawInfo);
    Producer producer;
    if (drawInfo)
        producer.renderable = Read<const void *>(drawInfo);
    if (producer.renderable && config.trackedModel)
        producer.trackedModel = config.trackedModel(producer.renderable);
    NotifyTracked(Event::TrackedModelEntry, producer.trackedModel);
    auto prior = activeProducer;
    activeProducer = producer.trackedModel ? &producer : nullptr;
    const auto result = stockModel(self, modelState, drawInfo);
    activeProducer = prior;
    return result;
}

void ObserveStudio(void *self, void *results, const void *studioInfo, void *bones, unsigned flags)
{
    const auto site = Relative(_ReturnAddress());
    auto *producer = activeProducer;
    if (producer)
        NotifyTracked(Event::TrackedStudioEntry, producer->trackedModel);
    if (producer && producer->renderable && studioInfo && (site == StudioReturnA || site == StudioReturnB))
    {
        producer->modelHeader = Read<const void *>(studioInfo);
        if (producer->modelHeader &&
            config.resolveOwner(producer->renderable, producer->modelHeader, producer->trackedModel, producer->owner) &&
            producer->owner.model == producer->trackedModel && producer->owner.renderable == producer->renderable &&
            producer->owner.session == config.session())
        {
            producer->snapshot = config.acquireSnapshot();
            Notify(Event::ModelApproved, producer->owner);
        }
        if (!producer->snapshot)
            NotifyTracked(Event::TrackedHeaderRejected, producer->trackedModel);
    }
    stockStudio(self, results, studioInfo, bones, flags);
    if (producer)
    {
        producer->modelHeader = nullptr;
        producer->snapshot.reset();
        producer->queue = nullptr;
        producer->identity = {};
    }
}

void *ObserveAdd(QueueExecutor method, std::size_t bytes, std::size_t alignmentMask)
{
    if (!started.load(std::memory_order_acquire))
        return stockAdd(method, bytes, alignmentMask);
    const auto site = Relative(_ReturnAddress());
    auto *producer = activeProducer;
    const bool eligible =
        producer && producer->snapshot && method == stockExecutor && site == OrdinaryQueueOwnership::AllocateReturn &&
        bytes == OrdinaryQueueOwnership::CommandBytes && alignmentMask == AlignmentMask && !producer->queue;
    auto *queue = stockAdd(eligible ? Replay : method, bytes, alignmentMask);
    if (eligible && queue)
    {
        const auto cmd = LocateCommand(queue, false);
        if (cmd.record)
        {
            ownership.ForgetWrapped(cmd.record);
            producer->queue = queue;
            producer->identity = {cmd.storage, cmd.record, producer->modelHeader,
                                  generation.fetch_add(1, std::memory_order_relaxed),
                                  OrdinaryQueueOwnership::CommandOpcode};
        }
    }
    return queue;
}

int ObserveAdvance(std::size_t bytes)
{
    const auto site = Relative(_ReturnAddress());
    auto *producer = activeProducer;
    if (producer && producer->queue && site == OrdinaryQueueOwnership::CommitReturn &&
        bytes == OrdinaryQueueOwnership::CommandBytes)
    {
        const auto cmd = LocateCommand(producer->queue, false);
        if (cmd.record && cmd.record == producer->identity.command && cmd.storage == producer->identity.queueStorage &&
            Read<const void *>(cmd.record, 0x10) == producer->modelHeader &&
            Relative(Read<const void *>(cmd.record)) == OrdinaryQueueOwnership::CommandOpcode &&
            ownership.Track(producer->identity, producer->owner, producer->modelHeader, producer->snapshot))
            Notify(Event::CommandRegistered, producer->owner);
        producer->queue = nullptr;
    }
    return stockAdvance(bytes);
}

// The material instance samples UniformNoise on each native color shader
// bind. All draws under that bind use the same opacity sample.
struct AlphaNoiseCommand
{
    std::uint32_t cookie = 0x314e5255;
    float sample = 0.5f;
    float padding[2]{};
};
static_assert(sizeof(AlphaNoiseCommand) == 16);
constexpr std::uint64_t TitanForegroundMaterial = 0xcdc9c4d89389496e;
constexpr std::uint64_t TitanForegroundShaderSet = 0x32d9ace65614ce0a;
constexpr std::uint64_t TitanForegroundPixelAsset = 0x7339fef16dc78f74;
thread_local Microsoft::WRL::ComPtr<ID3D11PixelShader> titanForegroundProgram;
thread_local AlphaNoiseCommand titanForegroundNoise;
thread_local std::uint64_t titanForegroundSession;
std::atomic<std::uint64_t> titanForegroundDraws;

void ObserveTitanForegroundBind(const void *shaderSet, const void *material)
{
    titanForegroundProgram.Reset();
    std::uint64_t guid{};
    if (!shaderSet || !ReadLiveField(material, 0, &guid, sizeof(guid)) || guid != TitanForegroundMaterial)
        return;
    const auto session = config.session();
    const auto lookup = Read<FindPakAsset>(reinterpret_cast<const void *>(imageBase + FindAssetGlobalRva));
    const void *materialSet{};
    const void *pixelAsset{};
    if (!session || lookup != reinterpret_cast<FindPakAsset>(imageBase + FindAssetRva) ||
        lookup(TitanForegroundShaderSet) != shaderSet ||
        !ReadLiveField(material, 0x48, &materialSet, sizeof(materialSet)) || materialSet != shaderSet ||
        !ReadLiveField(shaderSet, 0x38, &pixelAsset, sizeof(pixelAsset)) || !pixelAsset ||
        lookup(TitanForegroundPixelAsset) != pixelAsset)
        return;
    immediate->PSGetShader(&titanForegroundProgram, nullptr, nullptr);
    if (!titanForegroundProgram)
        return;
    thread_local std::minstd_rand rng([] {
        LARGE_INTEGER ticks{};
        QueryPerformanceCounter(&ticks);
        return static_cast<unsigned>(ticks.QuadPart) ^ GetCurrentThreadId();
    }());
    titanForegroundNoise.sample = std::generate_canonical<float, 24>(rng);
    titanForegroundSession = session;
}

std::unique_ptr<resource_heat::ScopedBinding> PrepareTitanForegroundDraw(ID3D11DeviceContext *context, UINT count)
{
    if (!titanForegroundProgram || context != immediate || !count || titanForegroundSession != config.session())
        return {};
    auto scope = resource_heat::ScopedBinding::BindOrdinary(context, titanForegroundProgram.Get(),
                                                            &titanForegroundNoise, sizeof(titanForegroundNoise));
    if (scope)
        titanForegroundDraws.fetch_add(1, std::memory_order_relaxed);
    return scope;
}

int ObserveSetup(void *self, std::uint64_t count, std::uint64_t options, void *rawMaterial)
{
    const auto site = Relative(_ReturnAddress());
    const auto result = stockSetup(self, count, options, rawMaterial);
    ObserveTitanForegroundBind(self, rawMaterial);
    if (fastDraw)
    {
        fastDraw->program = {};
        fastDraw->programModel = 0;
        if (fastReplay && site == FastSetupReturn && self)
        {
            const bool sonar = self == sonarShaderSet.load(std::memory_order_acquire);
            const bool monitor = self == monitorShaderSet.load(std::memory_order_acquire);
            const void *materialShaderSet = nullptr;
            const void *pixelAsset = nullptr;
            std::uint64_t guid = 0;
            if ((sonar || monitor) && ReadLiveField(rawMaterial, 0x48, &materialShaderSet, sizeof(materialShaderSet)) &&
                materialShaderSet == self && ReadLiveField(rawMaterial, 0, &guid, sizeof(guid)) &&
                ReadLiveField(self, 0x38, &pixelAsset, sizeof(pixelAsset)) && pixelAsset)
            {
                // The stock executor advances the queued command only after this callback returns.
                if (sonar && (guid == SonarMaterial || guid == Contracts[ContractIndex(SonarModel)].colorPassGuid))
                {
                    if (!fastDraw->attempted && config.hasSonarOwners())
                        PackFastDraw(*fastDraw, *fastReplay);
                    if (fastDraw->inputs)
                        fastDraw->programModel = SonarModel;
                }
                else if (monitor && guid == CameraMonitorMaterial)
                {
                    NotifyTracked(Event::FastDrawSelected, CameraMonitorModel);
                    if (!fastDraw->cameraAttempted && config.hasMonitorOwners())
                        PackFastCamera(*fastDraw, *fastReplay);
                    if (fastDraw->cameraSlot)
                        fastDraw->programModel = CameraMonitorModel;
                }
                if (fastDraw->programModel)
                {
                    if (fastDraw->programModel == SonarModel)
                        Notify(Event::FastDrawSelected, fastDraw->lease);
                    fastDraw->program.shaderSet = self;
                    fastDraw->program.pixelAsset = pixelAsset;
                    immediate->PSGetShader(&fastDraw->program.program, nullptr, nullptr);
                }
            }
        }
    }
    selectedShaderSet = nullptr;
    selectedPixelAsset = nullptr;
    if (!adapter || !replayOwner)
        return result;
    const auto index = ContractIndex(replayOwner->model);
    if (index == Contracts.size())
        return result;
    const auto &contract = Contracts[index];
    adapter->SetApproval(
        {contract.material, contract.writeMask, nullptr, contract.packet, contract.colorPassGuid, ResolveCameraFeed});
    std::uint64_t materialGuid = 0;
    if (site != OrdinaryDrawAdapter::SetupReturn || !ReadLiveField(rawMaterial, 0, &materialGuid, sizeof(materialGuid)))
        materialGuid = 0;
    if (adapter->ObserveSetup(site, materialGuid) == OrdinaryStatus::AwaitDraw)
    {
        const void *materialShaderSet = nullptr;
        const void *pixelAsset = nullptr;
        if (self && ReadLiveField(rawMaterial, 0x48, &materialShaderSet, sizeof(materialShaderSet)) &&
            materialShaderSet == self && ReadLiveField(self, 0x38, &pixelAsset, sizeof(pixelAsset)))
        {
            selectedShaderSet = self;
            selectedPixelAsset = pixelAsset;
        }
        Notify(Event::MaterialSelected, *replayOwner);
    }
    return result;
}

OrdinaryDrawResult PrepareDraw(ID3D11DeviceContext *context, std::uint32_t site, bool indexed, unsigned count)
{
    if (!adapter || !replayOwner)
        return {OrdinaryStatus::OutsideModel, nullptr};
    const auto index = ContractIndex(replayOwner->model);
    if (index == Contracts.size())
        return {OrdinaryStatus::OutsideModel, nullptr};
    const auto shaderSet = std::exchange(selectedShaderSet, nullptr);
    const auto pixelAsset = std::exchange(selectedPixelAsset, nullptr);
    {
        std::lock_guard guard(programLock);
        const auto &state = programs[index];
        if (state.session == replayOwner->session && state.armed)
            adapter->EnableBinding(state.armed.Get());
        else
            adapter->DisableBinding();
    }
    auto result = adapter->BeforeDraw(context, site, config.session(), indexed, count);
    if (result.status == OrdinaryStatus::Observed)
    {
        if (!result.b13Occupied && !result.t127Occupied && shaderSet && pixelAsset)
        {
            Microsoft::WRL::ComPtr<ID3D11PixelShader> program;
            context->PSGetShader(&program, nullptr, nullptr);
            if (program)
            {
                std::lock_guard guard(programLock);
                RememberProgram(SessionPrograms(index, replayOwner->session),
                                {std::move(program), shaderSet, pixelAsset});
            }
        }
        Notify(Event::DrawObserved, *replayOwner, result.b13Occupied, result.t127Occupied);
    }
    else if (result.status == OrdinaryStatus::Bound)
    {
        Notify(Event::DrawBound, *replayOwner);
        if (replayOwner->model == CameraMonitorModel)
            Notify(Event::CameraFeedReady, *replayOwner);
    }
    else if (result.status == OrdinaryStatus::NoPacket && replayOwner->model == CameraMonitorModel)
        Notify(Event::CameraFeedMissing, *replayOwner);
    else if (result.status == OrdinaryStatus::BindRejected)
        Notify(Event::BindRejected, *replayOwner, result.b13Occupied, result.t127Occupied);
    return result;
}

std::atomic<std::uint64_t> monitorRasterQueries;
std::atomic<std::uint64_t> monitorRasterSamples;
std::atomic<std::uint32_t> monitorTargetWidth;
std::atomic<std::uint32_t> monitorTargetHeight;
std::atomic<std::uint32_t> monitorTargetFormat;
std::atomic<std::uint32_t> monitorTextureInputs;
std::atomic<std::uint32_t> monitorColorWriteMask;
std::atomic<std::uint32_t> monitorColorReadback;
std::atomic<std::uint32_t> monitorMagentaPixels;
std::atomic<std::uint64_t> monitorMagentaBounds;

class MonitorRasterProbe
{
  public:
    explicit MonitorRasterProbe(ID3D11DeviceContext *context, bool bound) noexcept
    {
        if (!bound)
            return;

        auto &state = queryState_;
        const auto &owner = fastDraw->cameraLease;
        if (state.session != owner.session || state.entitySerial != owner.entitySerial ||
            state.entityIndex != owner.entityIndex)
        {
            state = {};
            state.session = owner.session;
            state.entitySerial = owner.entitySerial;
            state.entityIndex = owner.entityIndex;
            monitorRasterQueries.store(0, std::memory_order_relaxed);
            monitorRasterSamples.store(0, std::memory_order_relaxed);
            monitorTargetWidth.store(0, std::memory_order_relaxed);
            monitorTargetHeight.store(0, std::memory_order_relaxed);
            monitorTargetFormat.store(0, std::memory_order_relaxed);
            monitorTextureInputs.store(0, std::memory_order_relaxed);
            monitorColorWriteMask.store(0, std::memory_order_relaxed);
            monitorColorReadback.store(0, std::memory_order_relaxed);
            monitorMagentaPixels.store(0, std::memory_order_relaxed);
            monitorMagentaBounds.store(0, std::memory_order_relaxed);
        }
        if (state.colorCopyPending)
            ReadColorCopy(context, state);
        if (state.pending)
        {
            std::uint64_t samples = 0;
            const auto result =
                context->GetData(state.query.Get(), &samples, sizeof(samples), D3D11_ASYNC_GETDATA_DONOTFLUSH);
            if (result == S_FALSE)
                return;
            state.pending = false;
            if (result == S_OK)
            {
                monitorRasterSamples.fetch_add(samples, std::memory_order_relaxed);
                monitorRasterQueries.fetch_add(1, std::memory_order_relaxed);
            }
        }
        if (state.issued >= 8)
            return;
        if (!state.query)
        {
            Microsoft::WRL::ComPtr<ID3D11Device> device;
            context->GetDevice(&device);
            D3D11_QUERY_DESC desc{D3D11_QUERY_OCCLUSION, 0};
            if (FAILED(device->CreateQuery(&desc, &state.query)))
            {
                state.issued = 8;
                return;
            }
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> scanline;
            Microsoft::WRL::ComPtr<ID3D11SamplerState> sampler;
            context->PSGetShaderResources(0, 1, scanline.GetAddressOf());
            context->PSGetSamplers(2, 1, sampler.GetAddressOf());
            monitorTextureInputs.store((scanline ? 1u : 0u) | (sampler ? 2u : 0u), std::memory_order_relaxed);
            Microsoft::WRL::ComPtr<ID3D11BlendState> blend;
            context->OMGetBlendState(blend.GetAddressOf(), nullptr, nullptr);
            D3D11_BLEND_DESC blendDesc{};
            if (blend)
                blend->GetDesc(&blendDesc);
            monitorColorWriteMask.store(blend ? blendDesc.RenderTarget[0].RenderTargetWriteMask : 15u,
                                        std::memory_order_relaxed);
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView> target;
            context->OMGetRenderTargets(1, target.GetAddressOf(), nullptr);
            if (target)
            {
                Microsoft::WRL::ComPtr<ID3D11Resource> resource;
                Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
                target->GetResource(&resource);
                if (resource && SUCCEEDED(resource.As(&texture)))
                {
                    D3D11_TEXTURE2D_DESC textureDesc{};
                    texture->GetDesc(&textureDesc);
                    monitorTargetWidth.store(textureDesc.Width, std::memory_order_relaxed);
                    monitorTargetHeight.store(textureDesc.Height, std::memory_order_relaxed);
                    monitorTargetFormat.store(textureDesc.Format, std::memory_order_relaxed);
#ifdef RESOURCE_MONITOR_SOLID_PROBE
                    CaptureColorTarget(device.Get(), texture.Get(), textureDesc, state);
#endif
                }
            }
        }
        ++state.issued;
        context_ = context;
        context_->Begin(state.query.Get());
    }

    ~MonitorRasterProbe()
    {
        if (context_)
        {
            context_->End(queryState_.query.Get());
            queryState_.pending = true;
            if (queryState_.colorTarget)
            {
                context_->CopyResource(queryState_.colorCopy.Get(), queryState_.colorTarget.Get());
                queryState_.colorCopyPending = true;
                queryState_.colorTarget.Reset();
            }
        }
    }

  private:
    struct QueryState
    {
        Microsoft::WRL::ComPtr<ID3D11Query> query;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> colorTarget;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> colorCopy;
        std::uint64_t session{};
        std::uint32_t entitySerial{};
        std::uint32_t entityIndex{};
        unsigned issued{};
        bool pending{};
        bool colorCopyPending{};
    };

    static void CaptureColorTarget(ID3D11Device *device, ID3D11Texture2D *target, D3D11_TEXTURE2D_DESC desc,
                                   QueryState &state) noexcept
    {
        if (desc.Format != DXGI_FORMAT_R16G16B16A16_FLOAT || desc.MipLevels != 1 || desc.ArraySize != 1 ||
            desc.SampleDesc.Count != 1)
        {
            monitorColorReadback.store(3, std::memory_order_relaxed);
            return;
        }
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        desc.MiscFlags = 0;
        if (FAILED(device->CreateTexture2D(&desc, nullptr, &state.colorCopy)))
        {
            monitorColorReadback.store(3, std::memory_order_relaxed);
            return;
        }
        state.colorTarget = target;
        monitorColorReadback.store(1, std::memory_order_relaxed);
    }

    static void ReadColorCopy(ID3D11DeviceContext *context, QueryState &state) noexcept
    {
        D3D11_MAPPED_SUBRESOURCE mapping{};
        const auto result =
            context->Map(state.colorCopy.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapping);
        if (result == DXGI_ERROR_WAS_STILL_DRAWING)
            return;
        state.colorCopyPending = false;
        if (FAILED(result))
        {
            monitorColorReadback.store(3, std::memory_order_relaxed);
            state.colorCopy.Reset();
            return;
        }

        D3D11_TEXTURE2D_DESC desc{};
        state.colorCopy->GetDesc(&desc);
        unsigned pixels = 0, minX = desc.Width, minY = desc.Height, maxX = 0, maxY = 0;
        for (unsigned y = 0; y < desc.Height; ++y)
        {
            const auto *row = reinterpret_cast<const std::uint16_t *>(static_cast<const char *>(mapping.pData) +
                                                                      y * mapping.RowPitch);
            for (unsigned x = 0; x < desc.Width; ++x)
            {
                const auto *rgba = row + x * 4;
                if (rgba[0] != 0x4200 || (rgba[1] & 0x7fff) || rgba[2] != 0x4200)
                    continue;
                ++pixels;
                minX = (std::min)(minX, x);
                minY = (std::min)(minY, y);
                maxX = (std::max)(maxX, x);
                maxY = (std::max)(maxY, y);
            }
        }
        context->Unmap(state.colorCopy.Get(), 0);
        state.colorCopy.Reset();
        monitorMagentaPixels.store(pixels, std::memory_order_relaxed);
        if (pixels)
            monitorMagentaBounds.store(std::uint64_t(minX) | (std::uint64_t(minY) << 16) | (std::uint64_t(maxX) << 32) |
                                           (std::uint64_t(maxY) << 48),
                                       std::memory_order_relaxed);
        monitorColorReadback.store(2, std::memory_order_relaxed);
    }

    static thread_local QueryState queryState_;
    ID3D11DeviceContext *context_{};
};

thread_local MonitorRasterProbe::QueryState MonitorRasterProbe::queryState_;

std::unique_ptr<resource_heat::ScopedBinding> PrepareFastCameraDraw(ID3D11DeviceContext *context)
{
    const auto &evidence = fastDraw->program;
    const auto &lease = fastDraw->cameraLease;
    if (!evidence.program || !fastDraw->cameraSlot || context != immediate || lease.session != config.session())
        return {};
    const auto index = ContractIndex(CameraMonitorModel);
    if (index == Contracts.size())
        return {};
    if (ProgramArmed(index, lease.session, evidence))
    {
        const auto view = ResolveCameraFeed(context, *fastDraw->cameraSlot);
        if (!view)
        {
            Notify(Event::CameraFeedMissing, lease);
            return {};
        }
        const std::array<std::uint32_t, 4> command{0x31544352, 0, 0, 0};
        auto scope = resource_heat::ScopedBinding::BindTexture(context, evidence.program.Get(), command.data(),
                                                               static_cast<UINT>(sizeof(command)), view.Get());
        Notify(scope ? Event::DrawBound : Event::BindRejected, lease);
        if (scope)
            Notify(Event::CameraFeedReady, lease);
        return scope;
    }

    Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
    context->PSGetShader(&shader, nullptr, nullptr);
    if (shader.Get() == evidence.program.Get())
    {
        {
            std::lock_guard guard(programLock);
            RememberProgram(SessionPrograms(index, lease.session), evidence);
        }
        Notify(Event::DrawObserved, lease);
    }
    return {};
}

void STDMETHODCALLTYPE ObserveDrawIndexed(ID3D11DeviceContext *context, UINT count, UINT start, INT base)
{
    if (const auto alphaNoise = PrepareTitanForegroundDraw(context, count))
    {
        stockDrawIndexed(context, count, start, base);
        return;
    }
    const auto site = Relative(_ReturnAddress());
    if (fastDraw && fastDraw->programModel == CameraMonitorModel)
    {
        monitorDrawSite.store(site, std::memory_order_relaxed);
        if (site == FastIndexedReturn && count)
        {
            const auto scope = PrepareFastCameraDraw(context);
            const MonitorRasterProbe probe(context, scope != nullptr);
            stockDrawIndexed(context, count, start, base);
            return;
        }
    }
    const auto scope = PrepareDraw(context, site, true, count);
    stockDrawIndexed(context, count, start, base);
}

void STDMETHODCALLTYPE ObserveDraw(ID3D11DeviceContext *context, UINT count, UINT start)
{
    if (const auto alphaNoise = PrepareTitanForegroundDraw(context, count))
    {
        stockDraw(context, count, start);
        return;
    }
    const auto site = Relative(_ReturnAddress());
    if (fastDraw && fastDraw->programModel == CameraMonitorModel)
        monitorDrawSite.store(site, std::memory_order_relaxed);
    const auto scope = PrepareDraw(context, site, false, count);
    stockDraw(context, count, start);
}

void STDMETHODCALLTYPE ObserveDrawIndexedInstanced(ID3D11DeviceContext *context, UINT count, UINT instances, UINT start,
                                                   INT base, UINT firstInstance)
{
    if (const auto alphaNoise = PrepareTitanForegroundDraw(context, instances ? count : 0))
    {
        stockDrawIndexedInstanced(context, count, instances, start, base, firstInstance);
        return;
    }
    std::unique_ptr<resource_heat::ScopedBinding> scope;
    const auto site = Relative(_ReturnAddress());
    if (fastDraw && fastDraw->programModel == CameraMonitorModel)
    {
        monitorDrawSite.store(site, std::memory_order_relaxed);
        if (site == FastInstancedReturn && count && instances && firstInstance == 0 &&
            instances <= static_cast<UINT>(fastDraw->count))
        {
            const auto binding = PrepareFastCameraDraw(context);
            const MonitorRasterProbe probe(context, binding != nullptr);
            stockDrawIndexedInstanced(context, count, instances, start, base, firstInstance);
            return;
        }
    }
    if (fastDraw && fastDraw->programModel == SonarModel && site == FastInstancedReturn && context == immediate && count &&
        instances && firstInstance == 0)
    {
        const auto &lease = fastDraw->lease;
        if (lease.session != config.session() || instances > fastDraw->inputs->rows.size())
        {
            stockDrawIndexedInstanced(context, count, instances, start, base, firstInstance);
            return;
        }
        const auto index = ContractIndex(fastDraw->programModel);
        const auto &evidence = fastDraw->program;
        if (evidence.program && index != Contracts.size())
        {
            const auto session = lease.session;
            if (ProgramArmed(index, session, evidence))
            {
                const MeasureTicks measure(sonarBindTicks);
                if (sonarCacheSession != session)
                {
                    sonarBindingCache.Reset();
                    sonarCacheSession = session;
                }
                const auto &packet = *fastDraw->inputs;
                scope = resource_heat::ScopedBinding::BindRows(
                    context, evidence.program.Get(), &packet.command, sizeof(packet.command), packet.rows.data(),
                    static_cast<UINT>(packet.rows.size()), sizeof(SonarTintRow), &sonarBindingCache);
                Notify(scope ? Event::DrawBound : Event::BindRejected, fastDraw->lease);
            }
            else
            {
                Microsoft::WRL::ComPtr<ID3D11PixelShader> shader;
                context->PSGetShader(&shader, nullptr, nullptr);
                if (shader.Get() == evidence.program.Get())
                {
                    {
                        std::lock_guard guard(programLock);
                        RememberProgram(SessionPrograms(index, session), evidence);
                    }
                    Notify(Event::DrawObserved, lease);
                }
            }
        }
    }
    stockDrawIndexedInstanced(context, count, instances, start, base, firstInstance);
}

template <typename T> bool Attach(T &target, T hook) noexcept
{
    return DetourAttach(reinterpret_cast<void **>(&target), reinterpret_cast<void *>(hook)) == NO_ERROR;
}

bool CollectThreads(Handles &threads)
{
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return false;
    threads.Adopt(snapshot);
    const auto process = GetCurrentProcessId();
    const auto current = GetCurrentThreadId();
    THREADENTRY32 entry{sizeof(entry)};
    if (!Thread32First(snapshot, &entry))
        return false;
    do
    {
        if (entry.th32OwnerProcessID != process || entry.th32ThreadID == current)
            continue;
        auto handle =
            OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT | THREAD_QUERY_INFORMATION,
                       FALSE, entry.th32ThreadID);
        if (!handle)
        {
            if (GetLastError() == ERROR_INVALID_PARAMETER)
                continue;
            return false;
        }
        threads.Adopt(handle);
    } while (Thread32Next(snapshot, &entry));
    return GetLastError() == ERROR_NO_MORE_FILES;
}

bool EnlistThreads(const Handles &threads) noexcept
{
    if (DetourUpdateThread(GetCurrentThread()) != NO_ERROR)
        return false;
    for (std::size_t index = 1; index < threads.values.size(); ++index)
    {
        if (DetourUpdateThread(threads.values[index]) != NO_ERROR)
            return false;
    }
    return true;
}

template <typename T> T CodeAt(std::uint32_t rva) noexcept
{
    const auto code = reinterpret_cast<void *>(imageBase + rva);
    return Access(code, 16, true) ? reinterpret_cast<T>(code) : nullptr;
}

template <typename T> T GlobalAt(std::uint32_t rva) noexcept
{
    const auto global = reinterpret_cast<void *>(imageBase + rva);
    return Access(global, sizeof(T)) ? Read<T>(global) : nullptr;
}

} // namespace

bool StartOrdinaryObservation(const Config &offered) noexcept
{
    if (!offered.imageVerified || !offered.resolveOwner || !offered.acquireSnapshot || !offered.session ||
        !offered.trackedModel || !offered.hasDrawOwners || !offered.hasSonarOwners || !offered.hasMonitorOwners ||
        offered.bindEnabled || offered.approvedColorShader)
        return false;
    std::lock_guard guard(startupLock);
    if (started.load(std::memory_order_acquire))
        return false;
    const auto image = GetModuleHandleW(nullptr);
    if (!image || !offered.imageVerified(image))
        return false;
    imageBase = reinterpret_cast<std::uintptr_t>(image);
    // A verified on-disk image can still have an incompatible live patch.
    if (!SiteHas(ModelRva, {0x48, 0x89, 0x54, 0x24, 0x10}) ||
        !SiteHas(FastExecutorRva, {0x40, 0x53, 0x48, 0x83, 0xec, 0x30}) ||
        !SiteHas(FastModelsRva, {0x44, 0x89, 0x4c, 0x24, 0x20}) ||
        !SiteHas(FastInstancedCall, {0xff, 0x90, 0xa0, 0x00, 0x00, 0x00}) || !SiteHas(FastIndexedCall, {0xff, 0x50, 0x60}) ||
        !SiteHas(OrdinaryQueueOwnership::AllocateReturn - 6, {0xff, 0x15, 0xd6, 0x72, 0xd8, 0x0b}) ||
        !SiteHas(OrdinaryQueueOwnership::CommitReturn - 6, {0xff, 0x15, 0xb2, 0x71, 0xd8, 0x0b}) ||
        !SiteHas(OrdinaryDrawAdapter::SetupReturn - 3, {0xff, 0x50, 0x20}) ||
        !SiteHas(OrdinaryDrawAdapter::DrawIndexedReturn - 3, {0xff, 0x50, 0x60}) ||
        !SiteHas(OrdinaryDrawAdapter::DrawReturn - 3, {0xff, 0x50, 0x68}))
        return false;
    stockModel = CodeAt<DrawModel>(ModelRva);
    stockStudio = CodeAt<DrawStudio>(StudioRva);
    stockExecutor = CodeAt<QueueExecutor>(OrdinaryQueueOwnership::Executor);
    stockFastExecutor = CodeAt<QueueExecutor>(FastExecutorRva);
    stockFastModels = CodeAt<FastModels>(FastModelsRva);
    stockSetup = CodeAt<Setup>(SetupRva);
    stockAdd = GlobalAt<Add>(AddGlobalRva);
    stockAdvance = GlobalAt<Advance>(AdvanceGlobalRva);
    immediate = GlobalAt<ID3D11DeviceContext *>(ImmediateGlobalRva);
    if (!stockModel || !stockStudio || !stockExecutor || !stockFastExecutor || !stockFastModels || !stockSetup ||
        !Access(reinterpret_cast<void *>(stockAdd), 16, true) ||
        !Access(reinterpret_cast<void *>(stockAdvance), 16, true) || !Access(immediate, sizeof(void *)) ||
        immediate->GetType() != D3D11_DEVICE_CONTEXT_IMMEDIATE)
        return false;
    const auto methods = Read<void **>(immediate);
    if (!Access(methods, 21 * sizeof(void *)))
        return false;
    stockDrawIndexed = reinterpret_cast<DrawIndexed>(methods[12]);
    stockDraw = reinterpret_cast<Draw>(methods[13]);
    stockDrawIndexedInstanced = reinterpret_cast<DrawIndexedInstanced>(methods[20]);
    if (!Access(reinterpret_cast<void *>(stockDrawIndexed), 16, true) ||
        !Access(reinterpret_cast<void *>(stockDraw), 16, true) ||
        !Access(reinterpret_cast<void *>(stockDrawIndexedInstanced), 16, true))
        return false;
    // Keep this library resident once any command can carry its executor.
    HMODULE self;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&Replay), &self))
        return false;
    Handles threads;
    try
    {
        if (!CollectThreads(threads))
            return false;
    }
    catch (...)
    {
        return false;
    }
    if (DetourTransactionBegin() != NO_ERROR)
        return false;
    if (!Attach(stockModel, ObserveModel) || !Attach(stockStudio, ObserveStudio) || !Attach(stockAdd, ObserveAdd) ||
        !Attach(stockAdvance, ObserveAdvance) || !Attach(stockSetup, ObserveSetup) ||
        !Attach(stockDrawIndexed, ObserveDrawIndexed) || !Attach(stockDraw, ObserveDraw) ||
        !Attach(stockFastExecutor, ReplayFast) || !Attach(stockFastModels, ObserveFastModels) ||
        !Attach(stockDrawIndexedInstanced, ObserveDrawIndexedInstanced) || !EnlistThreads(threads))
    {
        DetourTransactionAbort();
        return false;
    }
    config = offered;
    if (DetourTransactionCommit() != NO_ERROR)
        return false;
    started.store(true, std::memory_order_release);
    return true;
}

bool RefreshFastObservationShaderSet(std::uint64_t model) noexcept
{
    if (!started.load(std::memory_order_acquire) || (model != SonarModel && model != CameraMonitorModel))
        return false;
    const auto lookup = GlobalAt<FindPakAsset>(FindAssetGlobalRva);
    const auto shaderSet = lookup && lookup == CodeAt<FindPakAsset>(FindAssetRva)
                               ? lookup(Contracts[ContractIndex(model)].shaderSet)
                               : nullptr;
    auto &published = model == SonarModel ? sonarShaderSet : monitorShaderSet;
    published.store(shaderSet, std::memory_order_release);
    return shaderSet != nullptr;
}

std::array<std::uint64_t, 2> SonarObserverMicroseconds() noexcept
{
    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        return {};
    const auto toMicroseconds = [&frequency](std::uint64_t ticks) {
        return static_cast<std::uint64_t>(static_cast<double>(ticks) * 1000000.0 / frequency.QuadPart);
    };
    return {toMicroseconds(sonarPackTicks.load(std::memory_order_relaxed)),
            toMicroseconds(sonarBindTicks.load(std::memory_order_relaxed))};
}

std::uint32_t MonitorLastDrawSite() noexcept
{
    return monitorDrawSite.load(std::memory_order_relaxed);
}

std::uint64_t TitanForegroundNoiseDraws() noexcept
{
    return titanForegroundDraws.load(std::memory_order_relaxed);
}

MonitorRasterStatus MonitorRasterization() noexcept
{
    return {
        monitorRasterQueries.load(std::memory_order_relaxed),  monitorRasterSamples.load(std::memory_order_relaxed),
        monitorTargetWidth.load(std::memory_order_relaxed),    monitorTargetHeight.load(std::memory_order_relaxed),
        monitorTargetFormat.load(std::memory_order_relaxed),   monitorTextureInputs.load(std::memory_order_relaxed),
        monitorColorWriteMask.load(std::memory_order_relaxed), monitorColorReadback.load(std::memory_order_relaxed),
        monitorMagentaPixels.load(std::memory_order_relaxed),  monitorMagentaBounds.load(std::memory_order_relaxed)};
}

bool EnableOrdinaryBinding(std::uint64_t material) noexcept
{
    if (!started.load(std::memory_order_acquire))
        return false;
    const auto lookup = GlobalAt<FindPakAsset>(FindAssetGlobalRva);
    if (lookup != CodeAt<FindPakAsset>(FindAssetRva) || !lookup)
        return false;
    const auto session = config.session();
    if (!session)
        return false;
    bool enabled = false;
    for (std::size_t index = 0; index < Contracts.size(); ++index)
    {
        if (material && Contracts[index].material != material)
            continue;
        const auto shaderSet = lookup(Contracts[index].shaderSet);
        const auto pixelAsset = lookup(Contracts[index].pixelAsset);
        if (!shaderSet || !pixelAsset)
            continue;
        std::lock_guard guard(programLock);
        auto &state = programs[index];
        if (state.session != session)
            continue;
        ID3D11PixelShader *candidate = nullptr;
        bool ambiguous = false;
        for (const auto &item : state.observed)
        {
            if (!item.program || item.shaderSet != shaderSet || item.pixelAsset != pixelAsset)
                continue;
            if (candidate && candidate != item.program.Get())
            {
                ambiguous = true;
                break;
            }
            candidate = item.program.Get();
        }
        if (!candidate || ambiguous || (state.armed && state.armed.Get() != candidate))
            continue;
        state.armed = candidate;
        state.armedSet = shaderSet;
        state.armedPixel = pixelAsset;
        enabled = true;
    }
    return enabled;
}

} // namespace resource::materials::native
