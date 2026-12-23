#include "formats/audio.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <malloc.h>

// Original adapter to the externally supplied RAD Audio container C API v1.
// ABI declarations: Epic Games Tools RAD Audio public headers. No licensed
// decoder implementation or copied inline header functions are included.
namespace rsr
{
namespace
{
[[noreturn]] void fail(std::string text)
{
    throw Error("RADAudio: " + text);
}
using Header = const void *(*)(const std::uint8_t *, std::size_t);
using Memory = std::int32_t (*)(const std::uint8_t *, std::size_t, std::uint32_t *);
using Open = std::int32_t (*)(const std::uint8_t *, std::size_t, void *, std::size_t);
using Examine = std::uint8_t (*)(const void *, const std::uint8_t *, std::size_t, std::uint32_t *);
using Decode = std::int16_t (*)(void *, const std::uint8_t *, std::size_t, float *, std::size_t, std::size_t *);
struct NativeDriver
{
    std::uint32_t version, type;
    void *metadata;
    void *open;
    void *notify;
    void *seek_frame;
    void *seek_direct;
    void *decode;
    void *block;
    void *close;
};
static_assert(sizeof(NativeDriver) == 72);
class Module
{
    HMODULE module_ = nullptr;

  public:
    Header header = nullptr;
    Memory memory = nullptr;
    Open open = nullptr;
    Examine examine = nullptr;
    Decode decode = nullptr;
    NativeDriver driver{};
    bool native_driver = false;
    explicit Module(const fs::path &configured)
    {
        if (configured.empty())
            fail("choose a user-owned RAD Audio v1 decoder DLL");
        std::vector<fs::path> candidates{fs::absolute(configured)};
        for (auto filename : {L"radawin64.dll", L"radaudio.dll", L"radaudio_decode.dll"})
        {
            auto paired = candidates.front().parent_path() / filename;
            if (std::find(candidates.begin(), candidates.end(), paired) == candidates.end() &&
                fs::is_regular_file(paired))
                candidates.push_back(std::move(paired));
        }
        for (const auto &path : candidates)
        {
            module_ =
                LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!module_)
                continue;
            const auto *base = reinterpret_cast<const std::uint8_t *>(module_);
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
            const auto size = nt->OptionalHeader.SizeOfImage;
            const auto valid = [&](const std::uint8_t *address, std::size_t length) {
                return address >= base && std::uint64_t(address - base) <= size &&
                       length <= size - std::uint64_t(address - base);
            };
            for (auto name : {"MilesDriverRegisterRADAudio", "MilesDriverRegisterRadAudio"})
            {
                const auto *entry = reinterpret_cast<const std::uint8_t *>(GetProcAddress(module_, name));
                if (!entry || !valid(entry, 12) || entry[0] != 0x48 || entry[1] != 0x8d || entry[2] != 0x15 ||
                    entry[7] != 0xe9)
                    continue;
                std::int32_t relative = 0;
                std::memcpy(&relative, entry + 3, 4);
                const auto *table = entry + 7 + relative;
                if (!valid(table, sizeof(driver)))
                    continue;
                std::memcpy(&driver, table, sizeof(driver));
                if (driver.version != 1 || driver.type != 6 || !driver.metadata || !driver.open || !driver.decode ||
                    !driver.block)
                    continue;
                bool functions = true;
                for (auto pointer : {driver.metadata, driver.open, driver.decode, driver.block})
                    functions = functions && valid(static_cast<const std::uint8_t *>(pointer), 1);
                if (functions)
                {
                    native_driver = true;
                    return;
                }
            }
            for (auto prefix : {"", "MIRA", "UERA"})
                for (auto suffix : {"", "_1"})
                {
                    auto symbol = [&](const char *name) {
                        const auto full = std::string(prefix) + name + suffix;
                        return GetProcAddress(module_, full.c_str());
                    };
                    header = reinterpret_cast<Header>(symbol("RadAGetFileHeader"));
                    memory = reinterpret_cast<Memory>(symbol("RadAGetMemoryNeededToOpen"));
                    open = reinterpret_cast<Open>(symbol("RadAOpenDecoder"));
                    examine = reinterpret_cast<Examine>(symbol("RadAExamineBlock"));
                    decode = reinterpret_cast<Decode>(symbol("RadADecodeBlock"));
                    if (header && memory && open && examine && decode)
                        return;
                }
            FreeLibrary(module_);
            module_ = nullptr;
        }
        fail("configured module and paired DLLs supply neither the Miles driver6 ABI nor RAD Audio v1 container API"
             " (RadA/MIRA/UERA); a licensed compatible decoder DLL is required");
    }
    ~Module()
    {
        if (module_)
            FreeLibrary(module_);
    }
    Module(const Module &) = delete;
};
struct State
{
    void *pointer = nullptr;
    explicit State(std::size_t bytes) : pointer(_aligned_malloc(bytes, 64))
    {
        if (!pointer)
            fail("decoder state allocation failed");
        std::memset(pointer, 0, bytes);
    }
    ~State() { _aligned_free(pointer); }
};
std::int16_t sample(float value)
{
    if (!std::isfinite(value))
        fail("decoder returned nonfinite PCM");
    return static_cast<std::int16_t>(
        std::clamp(std::lround(std::clamp(double(value), -1., 1.) * 32768), -32768l, 32767l));
}
AudioClip native_decode(Module &api, std::span<const std::uint8_t> input, std::string_view name)
{
    using Metadata =
        bool (*)(void *, std::size_t, std::uint16_t *, std::uint32_t *, std::uint32_t *, int *, std::uint32_t *);
    using OpenStream = std::uint8_t (*)(void *, std::size_t *, void *, void *);
    using Block = void (*)(void *, const char *, std::size_t, std::uint32_t *, std::uint32_t *, std::uint32_t *);
    using DecodeBlock =
        std::size_t (*)(void *, const char *, std::size_t, void *, std::size_t, std::uint32_t *, std::uint32_t *);
    std::uint16_t channels = 0;
    std::uint32_t rate = 0, frames = 0, unused = 0;
    int properties[4]{};
    if (!reinterpret_cast<Metadata>(api.driver.metadata)(const_cast<std::uint8_t *>(input.data()), input.size(),
                                                         &channels, &rate, &frames, properties, &unused))
        fail("Miles driver6 rejected source metadata");
    const auto memory = available_physical_memory();
    if (!channels || !rate || !frames || std::uint64_t(frames) * channels > memory / sizeof(std::int16_t) ||
        properties[0] <= 0 || std::uint64_t(properties[0]) > memory || properties[1] <= 0 ||
        std::uint64_t(properties[1]) > memory || properties[2] <= 0 || (properties[3] != 0 && properties[3] != 2))
        fail("Miles driver6 metadata is invalid or the PCM exceeds available memory");
    struct Cursor
    {
        std::span<const std::uint8_t> input;
        std::size_t at = 0;
        static std::uint32_t read(char *out, std::uint64_t bytes, void *context) noexcept
        {
            auto &self = *static_cast<Cursor *>(context);
            if (!out || bytes > UINT32_MAX || self.at > self.input.size())
                return 0;
            const auto count = std::min<std::uint64_t>(bytes, self.input.size() - self.at);
            std::memcpy(out, self.input.data() + self.at, static_cast<std::size_t>(count));
            self.at += static_cast<std::size_t>(count);
            return static_cast<std::uint32_t>(count);
        }
    } cursor{input};
    State state(static_cast<std::size_t>(properties[0]) + 64);
    std::size_t consumed_open = 0;
    if (!reinterpret_cast<OpenStream>(api.driver.open)(state.pointer, &consumed_open,
                                                       reinterpret_cast<void *>(&Cursor::read), &cursor))
        fail("Miles driver6 stream initialization failed");
    const auto scalar_bytes = properties[3] == 2 ? 4u : 2u;
    const auto capacity = std::size_t(properties[2]) * channels * scalar_bytes;
    State decoded(capacity + 64);
    AudioClip out;
    out.name = name;
    out.sample_rate = rate;
    out.channels = channels;
    out.samples.reserve(std::size_t(frames) * channels);
    std::size_t at = cursor.at, loops = 0;
    while (out.samples.size() / channels < frames)
    {
        if (++loops > std::uint64_t(frames) + 1024 || at >= input.size())
            fail("Miles driver6 source ended without declared frames");
        const auto available = std::min<std::size_t>(input.size() - at, static_cast<std::size_t>(properties[1]) + 64);
        std::uint32_t skip = 0, required = 0, minimum = 0;
        reinterpret_cast<Block>(api.driver.block)(state.pointer, reinterpret_cast<const char *>(input.data() + at),
                                                  available, &skip, &required, &minimum);
        if (skip || !required || required > available)
            fail("Miles driver6 returned unsupported block framing");
        std::uint32_t used = 0, produced = 0;
        reinterpret_cast<DecodeBlock>(api.driver.decode)(state.pointer,
                                                         reinterpret_cast<const char *>(input.data() + at), required,
                                                         decoded.pointer, capacity, &used, &produced);
        if (!used || used > required || produced > std::uint32_t(properties[2]))
            fail("Miles driver6 returned invalid block progress");
        const auto take = std::min<std::uint64_t>(produced, frames - out.samples.size() / channels);
        const auto count = static_cast<std::size_t>(take) * channels;
        if (properties[3] == 2)
        {
            const auto *values = static_cast<const float *>(decoded.pointer);
            for (std::size_t i = 0; i < count; ++i)
                out.samples.push_back(sample(values[i]));
        }
        else
        {
            const auto *values = static_cast<const std::int16_t *>(decoded.pointer);
            out.samples.insert(out.samples.end(), values, values + count);
        }
        at += used;
    }
    out.warnings.push_back("Decoded through the selected external Miles RAD Audio driver6 API;"
                           " licensed decoder code/binaries are not bundled.");
    return out;
}
}
AudioClip decode_rada_audio(std::span<const std::uint8_t> input, const fs::path &module, std::string_view name)
{
    View v{input};
    v.require(0, 40);
    Module api(module);
    if (api.native_driver)
        return native_decode(api, input, name);
    if (!api.header(input.data(), input.size()))
        fail("decoder rejected RAD Audio container header");
    const auto channels = v.u8(9), rate_index = v.u8(15); /* RAD Audio container sample-rate index (header byte 15) */
    constexpr std::array<std::uint32_t, 4> rates{24000, 32000, 44100, 48000};
    const auto frames = v.u64(16), file_size = v.u64(24);
    const auto entries = v.u16(32), block_max = v.u16(34);
    if (!channels || rate_index >= rates.size() || !frames ||
        frames > available_physical_memory() / sizeof(std::int16_t) / channels || file_size < 40 ||
        file_size > input.size() || !block_max)
        fail("RAD Audio container header is invalid or the PCM exceeds available memory");
    input = input.first(static_cast<std::size_t>(file_size));
    const auto seek_bits = std::uint64_t(v.u8(13) + v.u8(14)) * entries;
    const auto seek_bytes = entries ? std::uint64_t(64) + ((seek_bits + 63) / 64) * 8 : 0;
    const auto first = std::uint64_t(40) + v.u16(10) + seek_bytes;
    if (first > file_size)
        fail("stream header/seek table exceeds declared file");
    std::uint32_t required = 0;
    const auto status = api.memory(input.data(), input.size(), &required);
    if (status != 0 || !required || required > available_physical_memory())
        fail("decoder memory requirement exceeds available memory");
    State state(required);
    if (api.open(input.data(), input.size(), state.pointer, required) != 1)
        fail("decoder could not open the verified container");
    AudioClip out;
    out.name = name;
    out.sample_rate = rates[rate_index];
    out.channels = channels;
    out.samples.reserve(static_cast<std::size_t>(frames) * channels);
    constexpr std::size_t stride = 1024;
    std::vector<float> planes(stride * channels + 64);
    std::uint64_t cursor = first;
    std::size_t loops = 0;
    while (out.samples.size() / channels < frames)
    {
        if (++loops > frames + 1024 || cursor >= file_size)
            fail("source ended before declared frames were decoded");
        const auto available = static_cast<std::size_t>(std::min<std::uint64_t>(block_max, file_size - cursor));
        std::uint32_t needed = 0;
        if (api.examine(state.pointer, input.data() + cursor, available, &needed) != 0 || needed > available)
            fail("encoded block failed the decoder's size/shape check");
        std::size_t consumed = 0;
        const auto produced =
            api.decode(state.pointer, input.data() + cursor, available, planes.data(), stride, &consumed);
        if (produced < 0 || std::size_t(produced) > stride || !consumed || consumed > available)
            fail("decoder reported invalid block progress/frame count");
        const auto take =
            std::min<std::uint64_t>(static_cast<unsigned>(produced), frames - out.samples.size() / channels);
        for (std::size_t f = 0; f < take; ++f)
            for (unsigned c = 0; c < channels; ++c)
                out.samples.push_back(sample(planes[c * stride + f]));
        cursor += consumed;
    }
    out.warnings.push_back("Decoded through the explicitly selected external RAD Audio v1 container API;"
                           " licensed decoder code and binaries are not bundled.");
    return out;
}
}
