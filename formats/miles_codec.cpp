#include "formats/audio.hpp"
#include "foundation/map_vpk_source.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <bit>
#include <cstdlib>
#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <random>
#include <set>
#include <unordered_map>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <malloc.h>

// Original optional-codec adapter. Source/stream field facts derive from the
// saved ReSource audio declarations (r-ex/RSX contributors) and our authored
// animation-audio reader. Licensed codec implementation/source is not bundled.
namespace rsr
{
namespace
{
std::mutex codec_mutex;
fs::path configured_codec;
[[noreturn]] void fail(std::string message)
{
    throw Error("Miles: " + message);
}
// A codec DLL is accepted by its own version and the exports/ABI this adapter calls, never by a file hash.
struct LibraryFacts
{
    std::string version;
    std::set<std::string> exports;
};
std::string shown_version(const std::string &version)
{
    return version.empty() ? std::string("not stated in the file") : version;
}
// VERSIONINFO file version and export names, read from the DLL mapped as a resource image (no code runs).
LibraryFacts read_library_facts(const fs::path &path)
{
    LibraryFacts out;
    struct Image
    {
        HMODULE value = nullptr;
        ~Image()
        {
            if (value)
                FreeLibrary(value);
        }
    } image;
    const auto name = path_text(path.filename());
    image.value =
        LoadLibraryExW(fs::absolute(path).c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!image.value)
        fail(name + " cannot be read as a Windows DLL (Windows " + std::to_string(GetLastError()) + ")");
    if (const auto resource = FindResourceW(image.value, MAKEINTRESOURCEW(VS_VERSION_INFO), RT_VERSION))
    {
        const auto loaded = LoadResource(image.value, resource);
        const auto bytes_size = SizeofResource(image.value, resource);
        const auto *bytes = loaded ? static_cast<const std::uint8_t *>(LockResource(loaded)) : nullptr;
        for (DWORD at = 0; bytes && std::uint64_t(at) + sizeof(VS_FIXEDFILEINFO) <= bytes_size; at += 4)
        {
            VS_FIXEDFILEINFO info{};
            std::memcpy(&info, bytes + at, sizeof(info));
            if (info.dwSignature != VS_FFI_SIGNATURE)
                continue;
            out.version =
                std::to_string(HIWORD(info.dwFileVersionMS)) + "." + std::to_string(LOWORD(info.dwFileVersionMS)) +
                "." + std::to_string(HIWORD(info.dwFileVersionLS)) + "." + std::to_string(LOWORD(info.dwFileVersionLS));
            break;
        }
    }
    const auto *base =
        reinterpret_cast<const std::uint8_t *>(reinterpret_cast<std::uintptr_t>(image.value) & ~std::uintptr_t(3));
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || dos->e_lfanew < 0 ||
        std::uint64_t(dos->e_lfanew) + sizeof(IMAGE_NT_HEADERS64) > 4096)
        fail(name + " is not a Windows DLL");
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        fail(name + " is not a 64-bit Windows DLL");
    const std::uint64_t image_size = nt->OptionalHeader.SizeOfImage;
    const auto inside = [&](std::uint64_t rva, std::uint64_t bytes) {
        return rva <= image_size && bytes <= image_size - rva;
    };
    const auto &directory = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (directory.VirtualAddress && inside(directory.VirtualAddress, sizeof(IMAGE_EXPORT_DIRECTORY)))
    {
        const auto *exports = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY *>(base + directory.VirtualAddress);
        if (inside(exports->AddressOfNames, std::uint64_t(exports->NumberOfNames) * 4))
            for (DWORD i = 0; i < exports->NumberOfNames; ++i)
            {
                DWORD name_rva = 0;
                std::memcpy(&name_rva, base + exports->AddressOfNames + 4ull * i, 4);
                if (!inside(name_rva, 1))
                    continue;
                const auto *text = reinterpret_cast<const char *>(base + name_rva);
                out.exports.emplace(text, strnlen(text, static_cast<std::size_t>(image_size - name_rva)));
            }
    }
    return out;
}
// Every source decode and event expansion checks its codec DLL; the facts are read once per file revision
// (path, size and write time), so batch decodes do not map the same DLL image again for each source.
LibraryFacts library_facts(const fs::path &path)
{
    struct Revision
    {
        std::uintmax_t size = 0;
        fs::file_time_type written{};
        LibraryFacts facts;
    };
    static std::mutex facts_mutex;
    static std::map<fs::path, Revision> known;
    std::error_code error;
    const auto absolute = fs::absolute(path, error);
    const auto size = error ? 0 : fs::file_size(absolute, error);
    const auto written = error ? fs::file_time_type{} : fs::last_write_time(absolute, error);
    if (error)
        return read_library_facts(path);
    {
        std::lock_guard lock(facts_mutex);
        if (const auto found = known.find(absolute);
            found != known.end() && found->second.size == size && found->second.written == written)
            return found->second.facts;
    }
    auto facts = read_library_facts(absolute);
    std::lock_guard lock(facts_mutex);
    known[absolute] = {size, written, facts};
    return facts;
}
// Miles' own version query of a loaded runtime; the file version when it has none.
std::string loaded_version(HMODULE module, const fs::path &path)
{
    using Query = const char *(*)();
    if (const auto query = reinterpret_cast<Query>(GetProcAddress(module, "MilesGetVersionString")))
        if (const auto *text = query(); text && *text)
            return text;
    return shown_version(library_facts(path).version);
}
// Decoder ABI and table header of a Bink Audio driver version, from formats/profiles/formats/bink-audio.json.
struct BinkAbi
{
    std::string abi;
    std::uint32_t table_version = 0, table_type = 0;
};
BinkAbi bink_abi(const std::string &version)
{
    const auto *profile = rsr::map::rb_profile_json("formats/bink-audio.json");
    if (!profile || !profile->IsObject() || !profile->HasMember("decoder_abis") ||
        !(*profile)["decoder_abis"].IsArray() || !profile->HasMember("table_header") ||
        !(*profile)["table_header"].IsObject())
        fail("formats/profiles/formats/bink-audio.json is missing or unreadable");
    const auto key = [](const std::string &text) {
        std::array<std::uint32_t, 4> parts{};
        std::size_t at = 0;
        for (auto &part : parts)
        {
            if (at >= text.size())
                break;
            part = static_cast<std::uint32_t>(std::strtoul(text.c_str() + at, nullptr, 10));
            at = text.find('.', at);
            at = at == std::string::npos ? text.size() : at + 1;
        }
        return parts;
    };
    BinkAbi out;
    const auto &header = (*profile)["table_header"];
    if (header.HasMember("version") && header["version"].IsUint())
        out.table_version = header["version"].GetUint();
    if (header.HasMember("type") && header["type"].IsUint())
        out.table_type = header["type"].GetUint();
    const auto own = key(version);
    std::array<std::uint32_t, 4> best{};
    for (const auto &row : (*profile)["decoder_abis"].GetArray())
    {
        if (!row.IsObject() || !row.HasMember("abi") || !row.HasMember("from_version") || !row["abi"].IsString() ||
            !row["from_version"].IsString())
            continue;
        const auto from = key(row["from_version"].GetString());
        if (from <= own && (out.abi.empty() || best < from))
        {
            best = from;
            out.abi = row["abi"].GetString();
        }
    }
    return out;
}
// Empty when the DLL is a Bink Audio driver using the wanted decoder ABI; otherwise the reason in plain words.
std::string bink_problem(const fs::path &path, const std::string &wanted)
{
    const auto facts = library_facts(path);
    const auto name = path_text(path.filename());
    const auto version = shown_version(facts.version);
    if (!facts.exports.contains("MilesDriverRegisterBinkAudio"))
        return "Bink Audio codec " + name + " (version " + version +
               ") does not provide MilesDriverRegisterBinkAudio, which RUT calls to register the decoder";
    if (facts.version.empty())
        return "Bink Audio codec " + name +
               " does not state its version, so its decoder ABI cannot be chosen from formats/profiles/formats/bink-audio.json";
    const auto abi = bink_abi(facts.version).abi;
    if (abi != wanted)
        return "Bink Audio codec " + name + " (version " + version + ") uses the " +
               (abi.empty() ? std::string("unlisted") : abi) + " decoder ABI; this bank is decoded through the " +
               wanted + " ABI";
    return {};
}
std::string bink_block_problem(const fs::path &path)
{
    return bink_problem(path, "block_pcm16");
}
struct Source
{
    std::uint32_t id = 0, frames = 0, header_size = 0;
    std::uint16_t language = 0, patch = 0, rate = 0;
    std::uint64_t header = 0, data = 0, descriptor = 0;
    std::string name;
};
// Per-bank source table with lookups, so per-source decode and export stay O(log n) instead of
// rescanning every descriptor.
struct SourceIndex
{
    std::vector<Source> list;
    std::unordered_map<std::uint64_t, std::size_t> by_descriptor;
    std::unordered_map<std::uint32_t, std::size_t> by_id; // first descriptor with the id, in table order
    // Sorted unique stream data offsets per (language, patch) MSTR file.
    std::map<std::pair<std::uint16_t, std::uint16_t>, std::vector<std::uint64_t>> data_offsets;
};
const SourceIndex &source_index(const Package &p)
{
    static std::mutex index_mutex;
    static std::map<std::weak_ptr<const ByteStorage>, std::shared_ptr<SourceIndex>,
                    std::owner_less<std::weak_ptr<const ByteStorage>>>
        cache;
    std::lock_guard lock(index_mutex);
    for (auto it = cache.begin(); it != cache.end();)
        if (it->first.expired())
            it = cache.erase(it);
        else
            ++it;
    const std::weak_ptr<const ByteStorage> key = p.storage;
    if (const auto found = cache.find(key); found != cache.end())
        return *found->second;
    if (p.format != "audio" || p.version != 40)
        fail("source reader requires Miles bank v40");
    auto v = p.view();
    v.require(0, 200);
    const auto table = v.u64(0x50), strings = v.u64(0x80);
    const auto count = std::uint64_t(v.u32(0xa8)) + std::uint64_t(v.u32(0xa4)) * 8;
    v.require(table, count * 72);
    std::vector<Source> out;
    out.reserve(static_cast<std::size_t>(std::min<std::uint64_t>(count, std::uint64_t(v.u32(0xa8)) + v.u32(0xa4))));
    for (std::uint64_t i = 0; i < count; ++i)
    {
        const auto at = table + i * 72;
        Source s;
        s.descriptor = at;
        s.id = v.u32(at);
        s.language = v.u16(at + 4);
        s.patch = v.u16(at + 6);
        s.rate = v.u16(at + 12);
        s.header_size = v.u32(at + 32);
        s.frames = v.u32(at + 36);
        s.header = v.u64(at + 40);
        s.data = v.u64(at + 48);
        if (s.language != 0xffff && s.language != 0)
            continue;
        if (strings + s.id < strings)
            fail("source name offset overflow");
        s.name = v.cstring(strings + s.id, 1024);
        if (s.name.empty())
            continue;
        out.push_back(std::move(s));
    }
    auto result = std::make_shared<SourceIndex>();
    result->list = std::move(out);
    for (std::size_t i = 0; i < result->list.size(); ++i)
    {
        const auto &s = result->list[i];
        result->by_descriptor.emplace(s.descriptor, i);
        result->by_id.emplace(s.id, i);
        result->data_offsets[{s.language, s.patch}].push_back(s.data);
    }
    for (auto &[file, offsets] : result->data_offsets)
    {
        std::sort(offsets.begin(), offsets.end());
        offsets.erase(std::unique(offsets.begin(), offsets.end()), offsets.end());
    }
    const auto *stored = result.get();
    cache.emplace(key, std::move(result));
    return *stored;
}
const std::vector<Source> &sources(const Package &p)
{
    return source_index(p).list;
}
Source selected(const Package &p, const Asset &a)
{
    if (a.type != "miles_source" || a.version != 40)
        fail("asset is not a Miles v40 source");
    const auto &index = source_index(p);
    if (const auto found = index.by_descriptor.find(a.header.offset); found != index.by_descriptor.end())
        if (const auto &s = index.list[found->second]; s.id == a.guid && s.name == a.name)
            return s;
    fail("source identity differs from its original descriptor");
}
struct Stream
{
    fs::path path;
    std::uint64_t data = 0, end = 0;
    Bytes header;
};
Stream stream(const Package &p, const Source &s)
{
    if (!s.rate || !s.frames || s.header_size < 24)
        fail("source header/duration is invalid");
    auto name = path_text(p.path.stem());
    if (s.language == 0xffff)
        name += "_stream";
    else
        name += "_english";
    if (s.patch)
        name += "_patch_" + std::to_string(s.patch);
    Stream out;
    out.path = p.path.parent_path() / path_utf8(name + ".mstr");
    auto native = read_range(out.path, 0, 20);
    View v{native};
    if (v.u32(0) != 0x43535452 || v.u16(4) != 2 || v.u16(6) != s.language || v.u32(12) != s.patch ||
        v.u32(16) != p.view().u32(0x10))
        fail("MSTR build, language, patch or version does not match bank");
    const auto size = fs::file_size(out.path);
    out.data = std::uint64_t(v.u32(8)) + s.data;
    if (out.data < v.u32(8) || out.data > size || s.header > size || s.header_size > size - s.header)
        fail("source stream range is outside MSTR");
    out.header = read_range(out.path, s.header, s.header_size);
    if (View{out.header}.u32(0) == 0x46464952)
    {
        const auto extent = std::uint64_t(View{out.header}.u32(4)) + 8;
        if (extent < 12 || View{out.header}.u32(8) != 0x45564157)
            fail("Invalid RIFF/WAVE source");
        if (extent <= out.header.size())
        {
            out.header.resize(static_cast<std::size_t>(extent));
            out.end = out.data;
            return out;
        }
    }
    // The stream ends where the next source of the same MSTR file begins, or at the end of the file.
    out.end = size;
    const auto &offsets = source_index(p).data_offsets.at({s.language, s.patch});
    if (const auto next = std::upper_bound(offsets.begin(), offsets.end(), s.data); next != offsets.end())
    {
        const auto end = std::uint64_t(v.u32(8)) + *next;
        if (end > out.data && end < out.end)
            out.end = end;
    }
    return out;
}
using Read = std::uint32_t (*)(char *, std::uint64_t, void *);
using Metadata = bool (*)(void *, std::size_t, std::uint16_t *, std::uint32_t *, std::uint32_t *, int *,
                          std::uint32_t *);
using Open = std::uint8_t (*)(void *, std::size_t *, void *, void *);
using Decode = std::size_t (*)(void *, const char *, std::size_t, void *, std::size_t, std::uint32_t *,
                               std::uint32_t *);
using Block = void (*)(void *, const char *, std::size_t, std::uint32_t *, std::uint32_t *, std::uint32_t *);
struct Table
{
    std::uint32_t version, type;
    Metadata metadata;
    Open open;
    void *notify;
    void *seek_frame;
    void *seek_direct;
    Decode decode;
    Block block;
    void *close;
};
static_assert(sizeof(Table) == 72);
fs::path bink_codec_path()
{
    const auto path = audio_codec_path();
    if (path.empty())
        return {};
    const auto problem = bink_block_problem(path);
    if (problem.empty())
        return path;
    const auto paired = path.parent_path() / L"binkawin64.dll";
    if (fs::is_regular_file(paired) && !fs::equivalent(paired, path))
        return paired;
    fail(problem + ", and no other binkawin64.dll lies beside it");
}
class Codec
{
    HMODULE module = nullptr;

  public:
    Table table{};
    explicit Codec(const fs::path &path, const std::string &abi = "block_pcm16")
    {
        if (path.empty())
            fail("choose a user-owned binkawin64.dll in the codec setting");
        const auto absolute = fs::absolute(path);
        if (const auto problem = bink_problem(absolute, abi); !problem.empty())
            fail(problem);
        const bool streamed = abi == "streamed_float";
        const auto version = shown_version(library_facts(absolute).version);
        const auto expected = bink_abi(version);
        const auto label = "Bink Audio codec " + path_text(absolute.filename()) + " (version " + version + ")";
        module =
            LoadLibraryExW(absolute.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
            fail("cannot load codec DLL and its dependencies (Windows " + std::to_string(GetLastError()) + ")");
        try
        {
            const auto *entry =
                reinterpret_cast<const std::uint8_t *>(GetProcAddress(module, "MilesDriverRegisterBinkAudio"));
            if (!entry || entry[0] != 0x48 || entry[1] != 0x8d || entry[2] != 0x15)
                fail(
                    label +
                    ": MilesDriverRegisterBinkAudio does not pass a decoder table, so RUT cannot find the decode functions");
            std::int32_t relative = 0;
            std::memcpy(&relative, entry + 3, 4);
            const auto *data = entry + 7 + relative;
            const auto *base = reinterpret_cast<const std::uint8_t *>(module);
            const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
            const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
            const auto size = nt->OptionalHeader.SizeOfImage;
            if (data < base || std::uint64_t(data - base) > size || sizeof(Table) > size - std::uint64_t(data - base))
                fail(label + ": its decoder table lies outside the DLL");
            std::memcpy(&table, data, sizeof(table));
            if (table.version != expected.table_version || table.type != expected.table_type || !table.metadata ||
                !table.open || (streamed ? !table.notify : !table.decode || !table.block))
                fail(
                    label +
                    ": its decoder table is of another kind than formats/profiles/formats/bink-audio.json describes, or lacks the metadata, open, decode or block function RUT calls");
            for (auto pointer :
                 {reinterpret_cast<const void *>(table.metadata), reinterpret_cast<const void *>(table.open),
                  streamed ? static_cast<const void *>(table.notify) : reinterpret_cast<const void *>(table.decode),
                  streamed ? static_cast<const void *>(table.notify) : reinterpret_cast<const void *>(table.block)})
            {
                const auto *address = static_cast<const std::uint8_t *>(pointer);
                if (address < base || std::uint64_t(address - base) >= size)
                    fail(label + ": a decoder function lies outside the DLL");
            }
        }
        catch (...)
        {
            FreeLibrary(module);
            module = nullptr;
            throw;
        }
    }
    ~Codec()
    {
        if (module)
            FreeLibrary(module);
    }
    Codec(const Codec &) = delete;
};
} // namespace: miles_event_actions is shared with audio.cpp
Bytes miles_event_actions(std::span<const std::uint8_t> packed, std::size_t raw)
{
    if (packed.empty() || packed.size() > raw || raw > 65535)
        fail("invalid compressed event shape");
    const auto chosen = audio_codec_path();
    if (chosen.empty())
        fail("select a user-owned audio codec module for Miles event expansion");
    const auto dependency =
        lower(path_text(chosen.filename())) == "mileswin64.dll" ? chosen : chosen.parent_path() / L"mileswin64.dll";
    if (!library_facts(dependency).exports.contains("MilesEventGetDetails"))
        fail("Miles " + path_text(dependency.filename()) + " (version " +
             shown_version(library_facts(dependency).version) +
             ") does not provide MilesEventGetDetails, which RUT uses to expand compressed events");
    struct Holder
    {
        HMODULE value = nullptr;
        ~Holder()
        {
            if (value)
                FreeLibrary(value);
        }
    } holder;
    holder.value = LoadLibraryExW(fs::absolute(dependency).c_str(), nullptr,
                                  LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto miles = holder.value;
    if (!miles)
        fail("could not load the Miles event decoder " + path_text(dependency.filename()) +
             " and its dependencies (Windows " + std::to_string(GetLastError()) + ")");
    const auto label =
        "Miles " + path_text(dependency.filename()) + " (version " + loaded_version(miles, dependency) + ")";
    std::array<wchar_t, 32768> path{};
    const auto length = GetModuleFileNameW(miles, path.data(), static_cast<DWORD>(path.size()));
    std::error_code same_error;
    if (!length || length >= path.size() || !fs::equivalent(fs::path(path.data()), dependency, same_error))
        fail(label + ": Windows loaded another file than the chosen DLL");
    const auto *base = reinterpret_cast<const std::uint8_t *>(miles);
    const auto *dos = reinterpret_cast<const IMAGE_DOS_HEADER *>(base);
    const auto *nt = reinterpret_cast<const IMAGE_NT_HEADERS64 *>(base + dos->e_lfanew);
    const auto image_size = nt->OptionalHeader.SizeOfImage;
    const auto valid = [&](const std::uint8_t *address, std::size_t size) {
        return address >= base && std::uint64_t(address - base) <= image_size &&
               size <= image_size - std::uint64_t(address - base);
    };
    const auto *exported = reinterpret_cast<const std::uint8_t *>(GetProcAddress(miles, "MilesEventGetDetails"));
    if (!exported || !valid(exported, 0x180))
        fail(label + ": MilesEventGetDetails is missing or lies outside the DLL");
    const std::uint8_t prefix[] = {0x44, 0x88, 0x49, 0x08, 0x48, 0x8d, 0x42, 0x04, 0x4c, 0x89, 0x01};
    const std::uint8_t *expansion = nullptr;
    for (std::size_t i = 0; i < 0x17c; ++i)
        if (exported[i] == 0xe8)
        {
            std::int32_t relative = 0;
            std::memcpy(&relative, exported + i + 1, 4);
            const auto *target = exported + i + 5 + relative;
            if (valid(target, 0x37) && std::memcmp(target, prefix, sizeof(prefix)) == 0 && target[0x32] == 0xe9)
            {
                if (expansion)
                    fail(
                        label +
                        ": MilesEventGetDetails calls more than 1 event expansion helper, so RUT cannot tell which one decodes");
                expansion = target;
            }
        }
    if (!expansion)
        fail(label +
             ": MilesEventGetDetails does not call the event expansion helper RUT uses to decode compressed events");
    std::int32_t relative = 0;
    std::memcpy(&relative, expansion + 0x33, 4);
    const auto *target = expansion + 0x37 + relative;
    if (!valid(target, 16))
        fail(label + ": the event decoder lies outside the DLL");
    using Lzb = std::size_t (*)(const void *, std::size_t, void *, std::size_t);
    const auto decode = reinterpret_cast<Lzb>(const_cast<std::uint8_t *>(target));
    Bytes input(packed.begin(), packed.end());
    input.resize(input.size() + 64);
    Bytes output(raw + 64);
    if (decode(input.data(), packed.size(), output.data(), raw) != packed.size())
        fail("Miles event decoder did not consume its declared bytes");
    output.resize(raw);
    return output;
}
std::uint64_t miles_v40_action_length(View data, std::uint64_t at)
{
    data.require(at, 4);
    const std::uint64_t length = (data.u8(at) & 15) == 10 ? 4 : std::uint64_t(data.u16(at + 2)) * 4;
    if (length < 4 || length > data.size() - at)
        fail("event action crosses its declared range");
    return length;
}
MilesEventChoices miles_v40_play_choices(View data, std::uint64_t at, std::uint64_t length)
{
    MilesEventChoices out;
    for (auto &layer : miles_v40_play_layers(data, at, length))
        out.push_back(std::move(layer.choices));
    return out;
}
MilesEventLayers miles_v40_play_layers(View data, std::uint64_t at, std::uint64_t length)
{
    if (length < 0x80)
        fail("event Play action is too short");
    const auto end = at + length;
    const auto field = [&](unsigned offset) {
        return at + std::uint64_t(data.u16(at + offset)) * 4;
    };
    const auto group_base = field(0x72), layer_base = field(0x74), tree_base = field(0x76), group_table = field(0x7a);
    const unsigned group_count = data.u8(at + 0x61);
    if (group_table + 2ull * group_count > end)
        fail("event Play group table is outside action");
    MilesEventLayers layers;
    // Authored levels in dB (the same fields the ReAudition v40 packer writes): the Play action gain at +0x3C
    // and each layer's gain at +8. Non-finite values contribute 0 dB.
    const auto decibels = [&](std::uint64_t offset) {
        const auto value = double(std::bit_cast<float>(data.u32(offset)));
        return std::isfinite(value) ? value : 0.0;
    };
    const double action_db = decibels(at + 0x3c);
    // A selector node takes at least 8 bytes, so a record holds at most length/8 of them.
    const auto node_capacity = length / 8;
    for (unsigned g = 0; g < group_count; ++g)
    {
        const auto group = group_base + 4ull * data.u16(group_table + 2ull * g);
        if (group + 0x58 > end)
            fail("event Play group is outside action");
        const unsigned layer_count = data.u8(group + 4);
        const auto first = layer_base + 4ull * data.u8(group + 6);
        if (first + 0x20ull * layer_count > end)
            fail("event Play layers are outside action");
        for (unsigned l = 0; l < layer_count; ++l)
        {
            const auto ref = data.u32(first + 0x20ull * l);
            if (ref == UINT32_MAX)
                continue;
            // Child offsets are relative to the layer's selector root, not the tree base.
            const auto origin = tree_base + 4ull * ref;
            std::vector<std::pair<std::uint32_t, double>> choices;
            std::set<std::uint64_t> stack;
            std::uint64_t visits = 0;
            std::function<void(std::uint64_t, double)> visit = [&](std::uint64_t node, double weight) {
                if (++visits > node_capacity || node < at || node + 8 > end || !stack.insert(node).second)
                    fail("event selector is invalid");
                const auto node_tag = data.u8(node);
                const auto mode = node_tag & 7;
                const unsigned count = data.u16(node + 2);
                if (mode == 0)
                    choices.emplace_back(data.u32(node + 4), weight);
                else
                {
                    if (mode > 5)
                        fail("event selector mode is unknown");
                    const auto table = node + 12 + ((node_tag & 0x80) ? 4 : 0);
                    if (table + 2ull * count > end)
                        fail("event selector table is outside action");
                    std::vector<std::uint64_t> children;
                    children.reserve(count);
                    double total = 0;
                    for (unsigned i = 0; i < count; ++i)
                    {
                        const auto child = origin + 4ull * data.u16(table + 2ull * i);
                        if (child < at || child + 8 > end)
                            fail("event selector child is outside action");
                        children.push_back(child);
                        total += data.u8(child + 1);
                    }
                    // Random/shuffle/sequence/switch: no game state outside the game, so weights pick 1 variant.
                    for (const auto child : children)
                        visit(child, weight * (total ? data.u8(child + 1) / total : 1. / count));
                }
                stack.erase(node);
            };
            visit(origin, 1);
            if (!choices.empty())
                layers.push_back({std::move(choices), std::pow(10.0, (action_db + decibels(first + 0x20ull * l + 8)) / 20)});
        }
    }
    return layers;
}
namespace
{
struct Reader
{
    const Stream &source;
    std::ifstream file;
    std::uint64_t cursor = 0;
    bool failed = false;
    explicit Reader(const Stream &stream) : source(stream), file(stream.path, std::ios::binary)
    {
        if (!file)
            fail("cannot open source stream");
    }
    static std::uint32_t read(char *destination, std::uint64_t amount, void *opaque) noexcept
    {
        auto &self = *static_cast<Reader *>(opaque);
        try
        {
            if (!destination || amount > UINT32_MAX)
                return 0;
            const auto total = std::uint64_t(self.source.header.size()) + self.source.end - self.source.data;
            if (self.cursor > total)
                return 0;
            amount = std::min(amount, total - self.cursor);
            const auto original = amount;
            if (self.cursor < self.source.header.size())
            {
                const auto header = std::min<std::uint64_t>(amount, self.source.header.size() - self.cursor);
                std::memcpy(destination, self.source.header.data() + self.cursor, static_cast<std::size_t>(header));
                self.cursor += header;
                destination += header;
                amount -= header;
            }
            if (amount)
            {
                const auto offset = self.source.data + self.cursor - self.source.header.size();
                self.file.clear();
                self.file.seekg(static_cast<std::streamoff>(offset));
                self.file.read(destination, static_cast<std::streamsize>(amount));
                if (self.file.gcount() != static_cast<std::streamsize>(amount))
                {
                    self.failed = true;
                    return static_cast<std::uint32_t>(original - amount);
                }
                self.cursor += amount;
            }
            return static_cast<std::uint32_t>(original);
        }
        catch (...)
        {
            self.failed = true;
            return 0;
        }
    }
};
AudioClip decode(const Package &p, const Source &source)
{
    auto encoded = stream(p, source);
    View header{encoded.header};
    if (header.u32(0) == 0x46464952)
    {
        const auto extent = std::uint64_t(header.u32(4)) + 8;
        if (extent > encoded.header.size())
        {
            auto remaining = extent - encoded.header.size();
            if (remaining > encoded.end - encoded.data)
                fail("Truncated WAVE source tail");
            auto tail = read_range(encoded.path, encoded.data, remaining);
            encoded.header.insert(encoded.header.end(), tail.begin(), tail.end());
        }
        auto output = decode_wav(encoded.header, source.name);
        if (output.sample_rate != source.rate || !output.channels ||
            output.samples.size() / output.channels != source.frames)
            fail("PCM decoded shape differs from source descriptor");
        return output;
    }
    if (header.u32(0) != 0x42434631)
    {
        header.require(0, 40);
        const auto size = header.u64(24);
        if (size < 40 || size > std::uint64_t(encoded.header.size()) + encoded.end - encoded.data)
            fail("RAD Audio encoded extent exceeds its source stream");
        Bytes input(encoded.header.begin(), encoded.header.begin() + static_cast<std::size_t>(std::min<std::uint64_t>(
                                                                         size, encoded.header.size())));
        if (size > input.size())
        {
            auto payload = read_range(encoded.path, encoded.data, size - input.size());
            input.insert(input.end(), payload.begin(), payload.end());
        }
        auto output = decode_rada_audio(input, audio_codec_path(), source.name);
        if (output.sample_rate != source.rate || output.samples.size() / output.channels != source.frames)
            fail("RAD Audio decoded shape differs from source descriptor");
        return output;
    }
    Codec codec(bink_codec_path());
    std::uint16_t channels = 0;
    std::uint32_t rate = 0, frames = 0, unused = 0;
    int properties[4]{};
    if (!codec.table.metadata(encoded.header.data(), encoded.header.size(), &channels, &rate, &frames, properties,
                              &unused))
        fail("codec rejected source metadata");
    // The channel count is the codec's own (the stock stream holds 1, 2, 4, 6 and 8 channel sources); flags 0 is the
    // planar signed 16-bit output the block loop below reads.
    if (frames != source.frames || rate != source.rate)
        fail("codec metadata differs from the source descriptor: " + std::to_string(frames) + " frames at " +
             std::to_string(rate) + " Hz against " + std::to_string(source.frames) + " at " +
             std::to_string(source.rate));
    if (!channels || properties[0] <= 0 || properties[0] > 16 * 1024 * 1024 || properties[1] <= 0 ||
        properties[1] > 1024 * 1024 || properties[2] <= 0 || properties[2] > 65536 || properties[3] != 0)
        fail("codec metadata is outside the planar signed16 profile: channels " + std::to_string(channels) +
             ", state " + std::to_string(properties[0]) + ", packet " + std::to_string(properties[1]) +
             ", block frames " + std::to_string(properties[2]) + ", flags " + std::to_string(properties[3]));
    {
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (GlobalMemoryStatusEx(&memory) &&
            std::uint64_t(frames) * channels * sizeof(std::int16_t) > memory.ullAvailPhys)
            fail("decoded audio exceeds available memory");
    }
    struct State
    {
        void *data = nullptr;
        explicit State(std::size_t bytes) : data(_aligned_malloc(bytes, 64))
        {
            if (!data)
                fail("codec state allocation failed");
            std::memset(data, 0, bytes);
        }
        ~State() { _aligned_free(data); }
    } state(static_cast<std::size_t>(properties[0]) + 64);
    Reader reader(encoded);
    std::size_t read_count = 0;
    if (!codec.table.open(state.data, &read_count, reinterpret_cast<void *>(static_cast<Read>(&Reader::read)),
                          &reader) ||
        reader.failed)
        fail("codec could not initialize the source stream");
    if (reader.cursor > encoded.header.size())
        fail("codec initialization consumed unverified payload bytes");
    const auto total = std::uint64_t(encoded.header.size()) + encoded.end - encoded.data;
    // Packet buffers are reused across the block loop; each read resizes to its exact extent.
    auto read_virtual = [&](std::uint64_t at, std::uint64_t size, Bytes &bytes) {
        reader.cursor = at;
        bytes.resize(static_cast<std::size_t>(size));
        if (Reader::read(reinterpret_cast<char *>(bytes.data()), size, &reader) != size || reader.failed)
            fail("source virtual stream read failed");
    };
    Bytes prefix, block;
    std::uint64_t offset = reader.cursor;
    AudioClip out;
    out.name = source.name;
    out.channels = channels;
    out.sample_rate = rate;
    out.samples.reserve(std::size_t(frames) * channels);
    std::vector<std::int16_t> decoded(std::size_t(properties[2]) * channels + 64);
    std::size_t iterations = 0;
    while (out.samples.size() / channels < frames)
    {
        if (++iterations > std::uint64_t(frames) + 1)
            fail("codec block loop exceeded declared frame count");
        if (offset > total || total - offset < 4)
            fail("source ended before all frames decoded: " + std::to_string(out.samples.size() / channels) + "/" +
                 std::to_string(frames) + " frames after " + std::to_string(iterations - 1) + " packets");
        read_virtual(offset, std::min<std::uint64_t>(8, total - offset), prefix);
        std::uint32_t skip = 0, size = 0, minimum = 0;
        codec.table.block(state.data, reinterpret_cast<const char *>(prefix.data()), prefix.size(), &skip, &size,
                          &minimum);
        if (skip || size < 4 || size > std::uint32_t(properties[1]) + 16 || size > total - offset)
            fail("codec block extent is invalid: skip=" + std::to_string(skip) + " size=" + std::to_string(size) +
                 " max=" + std::to_string(properties[1]) + " prefix=" + std::to_string(View{prefix}.u32(0)) +
                 " cursor=" + std::to_string(reader.cursor) + " headers=" + std::to_string(encoded.header.size()));
        read_virtual(offset, size, block);
        block.resize(block.size() + 64); // zero padding past the packet, as the decoder may read ahead
        std::uint32_t consumed = 0, produced = 0;
        codec.table.decode(state.data, reinterpret_cast<const char *>(block.data()), size, decoded.data(),
                           decoded.size() * 2, &consumed, &produced);
        if (!consumed || consumed > size || !produced || produced > std::uint32_t(properties[2]))
            fail("codec returned invalid progress or frame count");
        const auto remaining = frames - out.samples.size() / channels;
        const auto take = std::min<std::size_t>(produced, remaining);
        // The decoder writes 1 plane of `produced` samples per channel; AudioClip samples are interleaved frames.
        const auto base = out.samples.size();
        out.samples.resize(base + take * channels);
        for (std::size_t channel = 0; channel < channels; ++channel)
            for (std::size_t frame = 0; frame < take; ++frame)
                out.samples[base + frame * channels + channel] = decoded[channel * std::size_t(produced) + frame];
        offset += consumed;
    }
    out.warnings.push_back("Decoded with the verified game-owned BinkAudio decoder.");
    return out;
}
}
// streamed_float ABI: the driver pulls the whole BCF stream through a callback and returns interleaved float frames.
struct Pull
{
    std::span<const std::uint8_t> bytes;
    std::size_t cursor = 0;
    static thread_local Pull *active;
    static std::int32_t read(void *, void *destination, std::uint32_t amount, std::uint32_t *end) noexcept
    {
        auto *self = active;
        if (!self || !destination)
            return 0;
        const auto count = std::min<std::size_t>(amount, self->bytes.size() - self->cursor);
        std::memcpy(destination, self->bytes.data() + self->cursor, count);
        self->cursor += count;
        if (end)
            *end = self->cursor >= self->bytes.size();
        return static_cast<std::int32_t>(count);
    }
};
thread_local Pull *Pull::active = nullptr;
// Frames the source's packets hold. It can be fewer than the header declares.
static std::uint64_t packet_frames(const View &data, std::uint32_t rate)
{
    const std::uint32_t full = rate < 22050 ? 480 : rate < 44100 ? 960 : 1920;
    std::uint64_t total = 0;
    for (std::size_t pos = 24 + 2 * std::size_t(data.u16(20)); pos < data.size();)
    {
        const auto sync = data.u16(pos);
        std::uint32_t size = data.u16(pos + 2), held = full, header = 4;
        if (size == 0xffff)
        {
            size = data.u16(pos + 4);
            held = data.u16(pos + 6);
            header = 8;
        }
        pos += header;
        if (sync != 0x9999 || !size || size > data.size() - pos)
            fail("source packet is invalid");
        pos += size;
        total += held;
    }
    return total;
}
AudioClip decode_streamed(const fs::path &codec_path, std::span<const std::uint8_t> bytes, const std::string &name)
{
    using Info =
        int (*)(const void *, std::uint32_t, std::uint16_t *, std::uint32_t *, std::uint32_t *, std::uint32_t *);
    using Start = int (*)(void *, void *, void *, decltype(&Pull::read));
    using Next = std::uint32_t (*)(void *, void *, float *, std::uint32_t, decltype(&Pull::read));
    constexpr std::uint32_t header_bytes = 24, request = 1024;
    if (bytes.size() < header_bytes || bytes.size() > UINT32_MAX)
        fail("encoded source extent is invalid");
    Codec codec(codec_path, "streamed_float");
    std::uint16_t channels = 0;
    std::uint32_t rate = 0, frames = 0, state_bytes = 0;
    if (reinterpret_cast<Info>(codec.table.metadata)(bytes.data(), header_bytes, &channels, &rate, &frames,
                                                     &state_bytes) != 1 ||
        !channels || !rate || !frames || !state_bytes)
        fail("codec rejected source metadata");
    const View header{bytes};
    if (channels != bytes[5] || rate != header.u16(6) || frames != header.u32(8))
        fail("codec metadata differs from the BCF header");
    {
        MEMORYSTATUSEX memory{sizeof(memory)};
        if (GlobalMemoryStatusEx(&memory) &&
            std::uint64_t(state_bytes) + std::uint64_t(frames) * channels * sizeof(std::int16_t) > memory.ullAvailPhys)
            fail("decoded audio exceeds available memory");
    }
    struct Aligned
    {
        void *data = nullptr;
        explicit Aligned(std::size_t size) : data(_aligned_malloc(size, 64))
        {
            if (!data)
                fail("codec allocation failed");
            std::memset(data, 0, size);
        }
        ~Aligned() { _aligned_free(data); }
    };
    Aligned state(std::size_t(state_bytes) + 64), block(std::size_t(request) * channels * sizeof(float) + 64);
    Pull pull{bytes};
    struct Scope
    {
        explicit Scope(Pull *p) { Pull::active = p; }
        ~Scope() { Pull::active = nullptr; }
    } scope(&pull);
    if (reinterpret_cast<Start>(codec.table.open)(nullptr, state.data, nullptr, &Pull::read) != 1)
        fail("codec could not initialize the source stream");
    AudioClip out;
    out.name = name;
    out.channels = channels;
    out.sample_rate = rate;
    out.samples.reserve(std::size_t(frames) * channels);
    const auto *floats = static_cast<const float *>(block.data);
    // Asking the decoder for frames past the last packet never returns, so those stay silent.
    const auto held = std::uint32_t(std::min<std::uint64_t>(frames, packet_frames(header, rate)));
    for (std::uint32_t done = 0; done < held;)
    {
        const auto want = std::min(request, held - done);
        const auto count = reinterpret_cast<Next>(codec.table.notify)(
            nullptr, state.data, static_cast<float *>(block.data), want, &Pull::read);
        if (!count || count > want)
            fail("source ended before all frames decoded: " + std::to_string(done) + "/" + std::to_string(frames));
        for (std::size_t i = 0; i < std::size_t(count) * channels; ++i)
            out.samples.push_back(
                static_cast<std::int16_t>(std::clamp(std::lround(floats[i] * 32768.0f), -32768l, 32767l)));
        done += count;
    }
    out.samples.resize(std::size_t(frames) * channels);
    out.warnings.push_back("Decoded with the game-owned BinkAudio decoder.");
    return out;
}
void set_audio_codec_path(const fs::path &path)
{
    std::lock_guard lock(codec_mutex);
    configured_codec = path.empty() ? fs::path{} : fs::absolute(path);
}
fs::path audio_codec_path()
{
    std::lock_guard lock(codec_mutex);
    return configured_codec;
}
fs::path find_codec(const fs::path &bank, const std::string &abi)
{
    auto folder = fs::absolute(bank).parent_path();
    for (unsigned depth = 0; depth < 6 && !folder.empty(); ++depth)
    {
        for (const auto &sub :
             {fs::path{}, fs::path("bin/x64_retail"), fs::path("bin/x64"), fs::path("bin"), fs::path("bin/win64")})
        {
            const auto candidate = folder / sub / "binkawin64.dll";
            std::error_code error;
            if (fs::is_regular_file(candidate, error) && !error && map::may_run_code_from(candidate))
                try
                {
                    if (bink_problem(candidate, abi).empty())
                        return candidate;
                }
                catch (const Error &)
                {
                }
        }
        const auto parent = folder.parent_path();
        if (parent == folder)
            break;
        folder = parent;
    }
    return {};
}
fs::path find_audio_codec(const fs::path &bank)
{
    auto found = find_codec(bank, "block_pcm16");
    // A bank copied out of the game plays with the decoder of the installed game.
    if (const auto game = map::environment_game_folder(); found.empty() && !game.empty())
        found = find_codec(game / bank.filename(), "block_pcm16");
    return found;
}
// The bank's own game decoder wins over the configured one, which may belong to another game.
AudioClip decode_miles_legacy_source(std::span<const std::uint8_t> bytes, const fs::path &bank, const std::string &name)
{
    auto codec = find_codec(bank, "streamed_float");
    if (codec.empty())
        if (const auto chosen = audio_codec_path(); !chosen.empty())
            for (const auto &candidate : {chosen, chosen.parent_path() / L"binkawin64.dll"})
            {
                std::error_code error;
                if (fs::is_regular_file(candidate, error) && bink_problem(candidate, "streamed_float").empty())
                {
                    codec = candidate;
                    break;
                }
            }
    if (codec.empty())
        fail(
            "No TF|2 binkawin64.dll found in the installed game of this bank. Choose that DLL in Settings > Paths > Miles decoder");
    return decode_streamed(codec, bytes, name);
}
bool auto_configure_audio_codec(const fs::path &bank)
{
    {
        std::lock_guard lock(codec_mutex);
        std::error_code error;
        if (!configured_codec.empty() && fs::is_regular_file(configured_codec, error))
            return true;
    }
    const auto found = find_audio_codec(bank);
    if (found.empty())
        return false;
    std::lock_guard lock(codec_mutex);
    std::error_code error;
    if (configured_codec.empty() || !fs::is_regular_file(configured_codec, error))
        configured_codec = found;
    return true;
}
std::vector<Asset> miles_source_assets(const Package &p)
{
    std::vector<Asset> out;
    for (const auto &source : sources(p))
    {
        Asset a;
        a.guid = source.id;
        a.name = source.name;
        a.type = "miles_source";
        a.version = 40;
        a.header = {source.descriptor, 72};
        a.native_export = true;
        a.blocker =
            audio_codec_path().empty()
                ? "Choose a compatible user-owned audio codec DLL for source playback."
                : "Decoded on selection with the configured codec; unsupported source formats are reported individually.";
        out.push_back(std::move(a));
    }
    return out;
}
AudioClip decode_miles_source(const Package &p, const Asset &a)
{
    return decode(p, selected(p, a));
}
AudioClip decode_miles_event(const Package &p, const Asset &a)
{
    return decode_miles_event(p, a, 0);
}
namespace
{
// Collects 1 choice set per Play layer (every group, every layer; layers overlap at time0) and follows
// nested-event actions (opcode 8) inside this bank. Non-audio actions (mix state, stop, controller,
// marker, emitter, settings, native no-ops) do not stop the walk.
void collect_miles_event_sources(const Package &p, const Asset &a, std::mt19937 &random,
                                 std::set<std::uint64_t> &events, MilesEventLayers &groups)
{
    if (!events.insert(a.header.offset).second)
        return;
    auto v = p.view();
    v.require(a.header.offset, 4);
    const auto raw = v.u16(a.header.offset), stored = v.u16(a.header.offset + 2);
    Bytes expanded;
    if (raw != stored)
    {
        expanded = miles_event_actions(v.slice(a.data.offset, stored).bytes, raw);
    }
    auto data = raw == stored ? v.slice(a.data.offset, stored) : View{expanded};
    for (std::uint64_t at = 0; at + 4 <= data.size();)
    {
        const auto tag = data.u8(at);
        const auto kind = tag & 15;
        const auto length = miles_v40_action_length(data, at);
        if (kind == 0)
            for (auto &layer : miles_v40_play_layers(data, at, length))
                groups.push_back(std::move(layer));
        else if (kind == 8)
        {
            if (length < 12)
                fail("nested event action is too short");
            const unsigned count = data.u8(at + 4);
            if (12 + 4ull * count > length)
                fail("nested event list is outside action");
            if (count)
            {
                const auto index = data.u32(at + 8);
                const unsigned pick = !data.u8(at + 5) && index < count
                                          ? index
                                          : std::uniform_int_distribution<unsigned>(0, count - 1)(random);
                const auto ref = data.u32(at + 12 + 4ull * pick);
                if (!(ref & 0x80000000u))
                {
                    auto name = v.cstring(v.u64(0x80) + ref, 1024);
                    if (!name.empty() && name.front() == '/')
                        name.erase(0, 1);
                    const auto slash = name.find('/');
                    const auto same = [](std::string_view x, std::string_view y) {
                        return std::ranges::equal(
                            x, y, [](unsigned char l, unsigned char r) { return std::tolower(l) == std::tolower(r); });
                    };
                    // "bank/event" in another bank stays external; plain or same-bank names resolve here.
                    if (slash == std::string::npos ||
                        same(std::string_view(name).substr(0, slash), path_text(p.path.stem())))
                    {
                        const auto child = std::string_view(name).substr(
                            name.rfind('/') == std::string::npos ? 0 : name.rfind('/') + 1);
                        for (const auto &other : p.assets)
                            if (other.type == "miles_event" && same(other.name, child))
                            {
                                collect_miles_event_sources(p, other, random, events, groups);
                                break;
                            }
                    }
                }
            }
        }
        at += length;
        if (tag & 16)
            break;
    }
    events.erase(a.header.offset);
}
}
// Stop, volume and other control events hold no Play layer of their own.
bool miles_event_plays_sound(const Package &p, const Asset &a)
{
    std::mt19937 random{0};
    std::set<std::uint64_t> events;
    MilesEventLayers groups;
    collect_miles_event_sources(p, a, random, events, groups);
    return !groups.empty();
}
MilesEventLayers resolve_miles_event_layers(const Package &p, const Asset &a)
{
    std::mt19937 random{0};
    std::set<std::uint64_t> events;
    MilesEventLayers groups;
    collect_miles_event_sources(p, a, random, events, groups);
    if (groups.empty())
        fail("event has no source Play layers");
    return groups;
}
MilesEventChoices resolve_miles_event_sources(const Package &p, const Asset &a)
{
    MilesEventChoices out;
    for (auto &layer : resolve_miles_event_layers(p, a))
        out.push_back(std::move(layer.choices));
    return out;
}
AudioClip decode_miles_event(const Package &p, const Asset &a, std::uint32_t variant_seed)
{
    std::mt19937 random(variant_seed);
    MilesEventLayers groups;
    {
        std::set<std::uint64_t> events;
        collect_miles_event_sources(p, a, random, events, groups);
    }
    if (groups.empty())
        fail("event has no source Play layers");
    std::uint64_t mixed_samples = 0;
    std::vector<AudioMixPart> parts;
    std::map<std::uint32_t, AudioClip> decoded;
    for (const auto &layer : groups)
    {
        const auto &choices = layer.choices;
        std::vector<double> weights;
        for (const auto &choice : choices)
            weights.push_back(choice.second);
        const auto id = choices[std::discrete_distribution<std::size_t>(weights.begin(), weights.end())(random)].first;
        if (id == UINT32_MAX)
            continue;
        auto found = decoded.find(id);
        if (found == decoded.end())
        {
            const auto &index = source_index(p);
            const auto item = index.by_id.find(id);
            if (item == index.by_id.end())
                fail("selected event source is absent from bank/language");
            found = decoded.emplace(id, decode(p, index.list[item->second])).first;
        }
        // Each Play group holds its own PCM copy; refuse a set larger than the RAM available now.
        mixed_samples += found->second.samples.size();
        {
            MEMORYSTATUSEX memory{sizeof(memory)};
            if (GlobalMemoryStatusEx(&memory) && mixed_samples * sizeof(std::int16_t) > memory.ullAvailPhys)
                fail("event decoded source set exceeds available memory");
        }
        parts.push_back({found->second, 0, float(layer.gain)});
    }
    if (parts.empty())
        fail("event selected only authored silent routes");
    AudioClip out;
    if (parts.size() == 1 && parts.front().gain == 1)
        out = std::move(parts.front().clip);
    else
        out = mix_audio_clips(parts);
    out.name = a.name;
    out.warnings.push_back(
        "One weighted variant per Play action uses the explicit preview seed; Play groups overlap at event time0 at their authored action and layer gain. Unknown game delay/pitch/controller graphs are not inferred.");
    return out;
}
double miles_event_level(const Package &p, const Asset &a)
{
    const auto &index = source_index(p);
    std::string unread;
    double level = 0;
    for (const auto &layer : resolve_miles_event_layers(p, a))
        for (const auto &[id, weight] : layer.choices)
        {
            if (id == UINT32_MAX || !(weight > 0))
                continue;
            const auto item = index.by_id.find(id);
            if (item == index.by_id.end())
            {
                unread = "event source is absent from bank/language";
                continue;
            }
            try
            {
                const auto clip = decode(p, index.list[item->second]);
                double squares = 0;
                for (const auto sample : clip.samples)
                    squares += double(sample) * sample;
                if (!clip.samples.empty())
                    level = std::max(level, std::sqrt(squares / double(clip.samples.size())) / 32768.0 * layer.gain);
            }
            catch (const std::exception &e)
            {
                unread = e.what();
            }
        }
    if (!(level > 0) && !unread.empty())
        fail(unread);
    return level;
}
bool miles_event_audible(const Package &p, const Asset &a)
{
    return miles_event_level(p, a) > 0;
}
ExportResult export_miles_source(const Package &p, const Asset &a, bool raw)
{
    const auto source = selected(p, a);
    if (raw)
    {
        auto input = stream(p, source);
        const bool wave = View{input.header}.u32(0) == 0x46464952;
        if (input.end > input.data)
        {
            const auto size =
                wave ? std::uint64_t(View{input.header}.u32(4)) + 8 - input.header.size() : input.end - input.data;
            if (size > input.end - input.data)
                fail("Truncated source tail");
            auto payload = read_range(input.path, input.data, size);
            input.header.insert(input.header.end(), payload.begin(), payload.end());
        }
        return {{{path_text(checked_relative(a.name)) + (wave ? ".wav" : ".bcf"), std::move(input.header)}},
                {"Original stream header and encoded source blocks; not decoded PCM."}};
    }
    return export_audio(decode(p, source), a.name);
}
}
