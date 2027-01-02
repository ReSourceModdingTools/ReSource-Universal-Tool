// Original native assembly of an explicitly selected authored Apex map mod.
#include "formats/package_parts.hpp"
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/map_project_io.hpp"
#include "formats/map_entity_output.hpp"
#include "formats/color_lut.hpp"
#include "formats/map_project_io.hpp"
#include "formats/rb_audio_zones_scripts.hpp"
#include "modules/ReBuild/map_mod_package.hpp"
#include "formats/rpak_resident_models.hpp"
#include "foundation/map_pak_lists.hpp"
#include "modules/ReBuild/map_mod_package_panel.hpp"
#include "foundation/map_mod_rpak_only.hpp"
#include "formats/wrap.hpp"
#include "foundation/map_vpk_source.hpp"
#include "modules/ReBuild/map_cubemap_vtf.hpp"
#include "modules/ReBuild/map_cubemap.hpp"
#include "modules/ReBuild/map_entity_previews.hpp"
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/map_naming.hpp"
#include "foundation/core.hpp"
#include "foundation/guid.hpp"
#include "formats/texture_export_options.hpp"
#include "formats/asset_profiles.hpp"
#include "formats/map_bsp_job.hpp"
#include "modules/ReBuild/map_entity_partition_header.hpp"
#include "formats/map_particle_precache.hpp"
#include "formats/map_scripts.hpp"
#include "formats/map_asset_isolation.hpp"
#include "formats/sequence.hpp"
#include "formats/map_static_props.hpp"
#include "modules/ReBuild/map_static_prop_rui.hpp"
#include "formats/map_places.hpp"
#include "formats/map_trigger_compile.hpp"
#include "modules/ReBuild/map_zipline.hpp"
#include "modules/ReBuild/map_skybox_compile.hpp"
#include "formats/map_navmesh.hpp"
#include "formats/map_npc_authoring.hpp"
#include "modules/ReBuild/map_ai_settings.hpp"
#include "formats/map_compile_panel.hpp"
#include "modules/ReBuild/map_ai_graph.hpp"
#include "modules/ReBuild/map_source_scene_assembly.hpp"
#include "modules/ReBuild/map_source_prop_lighting.hpp"
#include "modules/ReBuild/map_bsp_source_world_render.hpp"
#include "modules/ReBuild/map_world_collision_packet.hpp"
#include "modules/ReBuild/map_bsp_hierarchy.hpp"
#include <string_view>
#include <charconv>
#include <limits>
#include <bit>
#include <cmath>
#include "rapidjson/document.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#include <winternl.h>
#include <cstring>
#include <bit>
#include <rapidjson/stringbuffer.h>
#include <rapidjson/writer.h>
#include "foundation/crc32.hpp"
#include "formats/scratch.hpp"
#include "formats/stream_dedup.hpp"
#include "foundation/map_parallel.hpp"
namespace rsr::map
{
namespace
{
using Path = std::filesystem::path;
using J = rapidjson::Document;
using V = rapidjson::Value;
constexpr std::uint64_t max_copy = UINT64_MAX;
void need(bool good, const char *why)
{
    if (!good)
        throw Error(why);
}
void need(bool good, const std::string &why)
{
    if (!good)
        throw Error(std::string(why));
}
[[noreturn]] void os_error(const char *why)
{
    throw std::system_error(int(GetLastError()), std::system_category(), why);
}
struct Handle
{
    HANDLE value{INVALID_HANDLE_VALUE};
    Handle() = default;
    explicit Handle(HANDLE h) : value(h) {}
    Handle(const Handle &) = delete;
    Handle &operator=(const Handle &) = delete;
    Handle(Handle &&h) noexcept : value(std::exchange(h.value, INVALID_HANDLE_VALUE)) {}
    Handle &operator=(Handle &&h) noexcept
    {
        if (this != &h)
        {
            if (value != INVALID_HANDLE_VALUE)
                CloseHandle(value);
            value = std::exchange(h.value, INVALID_HANDLE_VALUE);
        }
        return *this;
    }
    ~Handle()
    {
        if (value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
    }
    HANDLE get() const { return value; }
};
struct Hash
{
    BCRYPT_ALG_HANDLE alg{};
    BCRYPT_HASH_HANDLE hash{};
    Hash()
    {
        need(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
             "Cannot open SHA256 provider");
        if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) < 0)
        {
            BCryptCloseAlgorithmProvider(alg, 0);
            alg = nullptr;
            throw Error("Cannot create SHA256 state");
        }
    }
    ~Hash()
    {
        if (hash)
            BCryptDestroyHash(hash);
        if (alg)
            BCryptCloseAlgorithmProvider(alg, 0);
    }
    void update(std::span<const std::uint8_t> b)
    {
        need(b.size() <= ULONG_MAX &&
                 BCryptHashData(hash, const_cast<PUCHAR>(b.data()), static_cast<ULONG>(b.size()), 0) >= 0,
             "SHA256 update failed");
    }
    std::string finish()
    {
        std::array<unsigned char, 32> bytes{};
        need(BCryptFinishHash(hash, bytes.data(), 32, 0) >= 0, "SHA256 finish failed");
        constexpr char hex[] = "0123456789abcdef";
        std::string out;
        for (auto b : bytes)
        {
            out += hex[b >> 4];
            out += hex[b & 15];
        }
        return out;
    }
};
void cancelled(const MapModPackageOptions &o)
{
    if (o.cancel && o.cancel->load(std::memory_order_relaxed))
        throw Error("Map mod packaging cancelled before publication");
}
std::string folded(const Path &p)
{
    return lower(path_text(p));
}
bool inside(const Path &a, const Path &b)
{
    auto x = folded(a), y = folded(b);
    return x == y || (x.size() > y.size() && x.compare(0, y.size(), y) == 0 && x[y.size()] == '/');
}
bool leaf(std::string_view s)
{
    if (s.empty() || s.size() > 255)
        return false;
    for (unsigned char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-'))
            return false;
    auto n = lower(std::string(s));
    if (n == "con" || n == "prn" || n == "aux" || n == "nul")
        return false;
    return !(n.size() == 4 && (n.starts_with("com") || n.starts_with("lpt")) && n[3] >= '0' && n[3] <= '9');
}
// One Windows path component: NTFS names are at most 255 UTF-16 units; separators, "."/"..", reserved device
// names, <>:"|?* and control characters are refused, as is a trailing dot or space (Windows strips them).
bool path_component(std::string_view s)
{
    if (s.empty() || s.size() > 255 || s == "." || s == ".." || s.back() == '.' || s.back() == ' ')
        return false;
    for (unsigned char c : s)
        if (c < 32 || std::string_view("<>:\"/\\|?*").find(char(c)) != std::string_view::npos)
            return false;
    auto n = lower(std::string(s.substr(0, s.find('.'))));
    if (n == "con" || n == "prn" || n == "aux" || n == "nul")
        return false;
    return !(n.size() == 4 && (n.starts_with("com") || n.starts_with("lpt")) && n[3] >= '0' && n[3] <= '9');
}
bool map_name(std::string_view s)
{
    return map_name_valid(s) && leaf(s);
}
void plain_chain(const Path &p)
{
    need(p.is_absolute(), "Packaging paths must resolve to absolute paths");
    Path current;
    for (const auto &part : p)
    {
        current /= part;
        if (current == p.root_name())
            continue;
        auto attr = GetFileAttributesW(current.c_str());
        if (attr == INVALID_FILE_ATTRIBUTES)
            os_error("Inspect packaging path");
        need(!(attr & FILE_ATTRIBUTE_REPARSE_POINT), "Reparse points and symlinks are refused in packaging paths");
    }
}
Handle open_file(const Path &p, bool directory = false, bool rename = false)
{
    auto h = CreateFileW(p.c_str(),
                         (directory ? (FILE_READ_ATTRIBUTES | FILE_TRAVERSE | SYNCHRONIZE) : GENERIC_READ) |
                             (rename ? DELETE : 0),
                         FILE_SHARE_READ | (directory ? FILE_SHARE_WRITE : 0), nullptr, OPEN_EXISTING,
                         FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0), nullptr);
    if (h == INVALID_HANDLE_VALUE)
        os_error(("Open immutable packaging input " + path_text(p, false)).c_str());
    Handle out(h);
    FILE_ATTRIBUTE_TAG_INFO info{};
    need(GetFileInformationByHandleEx(h, FileAttributeTagInfo, &info, sizeof(info)) != 0,
         "Cannot inspect packaging handle attributes");
    need(!(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
             bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory,
         "Packaging object has wrong type or is a reparse point");
    return out;
}
// SDK/official NtCreateFile contract: RootDirectory pins the selected directory;
// ObjectName is one relative component. No unrelated ancestor handle is opened.
Handle relative_file(HANDLE root, const Path &name, bool directory = false, bool rename = false, bool create = false,
                     bool writable = false, bool *collision = nullptr)
{
    auto leafname = name.wstring();
    need(!leafname.empty() && leafname != L"." && leafname != L".." &&
             leafname.find_first_of(L"\\/:") == leafname.npos && leafname.size() < 32767,
         "Unsafe relative native file component");
    using Create = decltype(&::NtCreateFile);
    static const auto create_file = []() {
        auto proc = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtCreateFile");
        need(proc != nullptr, "Windows NtCreateFile is unavailable");
        Create fn{};
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }();
    UNICODE_STRING unicode{};
    unicode.Buffer = leafname.data();
    unicode.Length = static_cast<USHORT>(leafname.size() * sizeof(wchar_t));
    unicode.MaximumLength = unicode.Length;
    OBJECT_ATTRIBUTES attrs{};
    attrs.Length = sizeof(attrs);
    attrs.RootDirectory = root;
    attrs.ObjectName = &unicode;
    attrs.Attributes = OBJ_CASE_INSENSITIVE;
    IO_STATUS_BLOCK status{};
    HANDLE raw = INVALID_HANDLE_VALUE;
    ACCESS_MASK access = SYNCHRONIZE | (directory ? (FILE_READ_ATTRIBUTES | FILE_TRAVERSE) : GENERIC_READ) |
                         (rename ? DELETE : 0) | (writable ? GENERIC_WRITE : 0);
    auto result = create_file(&raw, access, &attrs, &status, nullptr, FILE_ATTRIBUTE_NORMAL,
                              FILE_SHARE_READ | (directory ? FILE_SHARE_WRITE : 0), create ? FILE_CREATE : FILE_OPEN,
                              FILE_OPEN_REPARSE_POINT | FILE_SYNCHRONOUS_IO_NONALERT |
                                  (directory ? FILE_DIRECTORY_FILE : FILE_NON_DIRECTORY_FILE),
                              nullptr, 0);
    if (result < 0)
    {
        if (collision && static_cast<ULONG>(result) == 0xc0000035u)
        {
            *collision = true;
            return {};
        }
        throw Error("Relative file operation failed for " + path_text(name) + " (NTSTATUS " +
                    std::to_string(static_cast<ULONG>(result)) + ")");
    }
    Handle handle(raw);
    FILE_ATTRIBUTE_TAG_INFO info{};
    need(GetFileInformationByHandleEx(raw, FileAttributeTagInfo, &info, sizeof(info)) != 0 &&
             !(info.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
             bool(info.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) == directory,
         "Relative packaging object has wrong type/reparse attributes");
    if (collision)
        *collision = false;
    return handle;
}
Handle beneath(HANDLE root, const Path &relative, std::vector<Handle> &pinned)
{
    need(!relative.empty() && !relative.is_absolute(), "Source path is not relative to selected directory");
    auto current = root;
    for (auto it = relative.begin(); it != relative.end(); ++it)
    {
        auto next = it;
        ++next;
        if (next == relative.end())
            return relative_file(current, *it);
        auto directory = relative_file(current, *it, true);
        current = directory.get();
        pinned.push_back(std::move(directory));
    }
    throw Error("Empty relative source path");
}
std::uint64_t size(HANDLE h)
{
    LARGE_INTEGER n{};
    need(GetFileSizeEx(h, &n) && n.QuadPart >= 0, "Cannot inspect packaging file size");
    return static_cast<std::uint64_t>(n.QuadPart);
}
void seek(HANDLE h, std::uint64_t at)
{
    need(at <= INT64_MAX, "Packaging seek exceeds signed file size");
    LARGE_INTEGER n{};
    n.QuadPart = static_cast<LONGLONG>(at);
    need(SetFilePointerEx(h, n, nullptr, FILE_BEGIN) != 0, "Packaging file seek failed");
}
// RPAK v8 (S3) file header: byte offsets of the fields packaging admission reads, and the table entry sizes that
// locate the asset table after the header (header, starpak path blocks, segments, pages, pointers, then assets).
namespace rpak_v8_header
{
constexpr std::uint64_t magic_value = 0x6b615052; // "RPak"
constexpr std::size_t size = 128, magic = 0, version = 4, flags = 6, compressed_size = 24, decompressed_size = 48,
                      starpak_paths_size = 72, opt_starpak_paths_size = 74, segment_count = 76, page_count = 78,
                      patch_index = 80, pointer_count = 84, asset_count = 88;
constexpr std::uint64_t segment_entry = 16, page_entry = 12, pointer_entry = 8, asset_entry = 80;
}
// Reads take the file's own size; callers that copy a known span pass that span.
constexpr std::uint64_t whole_file = (std::numeric_limits<std::uint64_t>::max)();
Bytes read(HANDLE h, std::uint64_t limit)
{
    auto n = size(h);
    need(n <= limit && n <= SIZE_MAX, "Packaging metadata/input exceeds byte limit");
    Bytes b(static_cast<std::size_t>(n));
    seek(h, 0);
    std::size_t at = 0;
    while (at < b.size())
    {
        DWORD got{};
        auto want = static_cast<DWORD>(std::min<std::size_t>(b.size() - at, 1024 * 1024));
        need(ReadFile(h, b.data() + at, want, &got, nullptr) && got == want, "Packaging input read failed");
        at += got;
    }
    return b;
}
Bytes part(HANDLE h, std::uint64_t at, std::size_t n)
{
    need(at <= size(h) && n <= size(h) - at, "Packaging metadata range exceeds file");
    seek(h, at);
    Bytes b(n);
    DWORD got{};
    need(n <= MAXDWORD && ReadFile(h, b.data(), static_cast<DWORD>(n), &got, nullptr) && got == n,
         "Packaging metadata read failed");
    return b;
}
std::uint64_t integer(std::span<const std::uint8_t> b, std::size_t at, unsigned n)
{
    need(at <= b.size() && n <= b.size() - at && n <= 8, "Truncated package metadata integer");
    std::uint64_t v = 0;
    for (unsigned i = 0; i < n; ++i)
        v |= std::uint64_t(b[at + i]) << (i * 8);
    return v;
}
J json(const Bytes &b, std::size_t maximum = whole_file)
{
    need(b.size() <= maximum, "Packaging JSON exceeds the bytes its caller expects");
    unsigned depth = 0;
    bool quote = false, escape = false;
    for (auto c : b)
    {
        if (quote)
        {
            if (escape)
                escape = false;
            else if (c == '\\')
                escape = true;
            else if (c == '"')
                quote = false;
        }
        else if (c == '"')
            quote = true;
        else if (c == '{' || c == '[')
            ++depth;
        else if (c == '}' || c == ']')
        {
            need(depth > 0, "Unbalanced packaging JSON");
            --depth;
        }
    }
    need(!quote && !depth, "Unterminated packaging JSON");
    J d;
    d.Parse<rapidjson::kParseIterativeFlag | rapidjson::kParseValidateEncodingFlag>(
        reinterpret_cast<const char *>(b.data()), b.size());
    need(!d.HasParseError() && d.IsObject(), "Invalid packaging JSON object");
    std::set<std::string> keys;
    for (auto i = d.MemberBegin(); i != d.MemberEnd(); ++i)
        need(keys.insert(std::string(i->name.GetString(), i->name.GetStringLength())).second,
             "Duplicate packaging JSON key");
    return d;
}
std::string text(const V &o, const char *key)
{
    need(o.IsObject() && o.HasMember(key) && o[key].IsString(), "Required packaging JSON text field missing");
    std::string s(o[key].GetString(), o[key].GetStringLength());
    need(s.find('\0') == std::string::npos, "Packaging JSON contains embedded NUL");
    return s;
}
std::string crc_hex(std::uint32_t n)
{
    constexpr char hex[] = "0123456789abcdef";
    std::string s(8, '0');
    for (int i = 7; i >= 0; --i)
    {
        s[static_cast<std::size_t>(i)] = hex[n & 15];
        n >>= 4;
    }
    return s;
}
struct Digest
{
    std::uint64_t bytes{};
    std::uint32_t crc{};
    std::string sha;
};
// Only admission needs the CRC for archive entries. Copies and readback use SHA-256 and length.
Digest digest(HANDLE source, const MapModPackageOptions &o, HANDLE output = INVALID_HANDLE_VALUE,
              Hash *archive = nullptr, HANDLE mirror = INVALID_HANDLE_VALUE, bool compute_crc = false)
{
    seek(source, 0);
    Hash hash;
    Bytes buffer(1024 * 1024);
    Digest d;
    auto remaining = size(source);
    while (remaining)
    {
        cancelled(o);
        DWORD got{};
        auto want = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        need(ReadFile(source, buffer.data(), want, &got, nullptr) && got == want, "Streaming packaging read failed");
        hash.update({buffer.data(), got});
        if (archive)
            archive->update({buffer.data(), got});
        if (compute_crc)
            d.crc = crc32_of({buffer.data(), got}, d.crc);
        for (HANDLE destination : {output, mirror})
            if (destination != INVALID_HANDLE_VALUE)
            {
                DWORD written{};
                need(WriteFile(destination, buffer.data(), got, &written, nullptr) && written == got,
                     "Streaming packaging copy failed");
            }
        d.bytes += got;
        remaining -= got;
    }
    d.sha = hash.finish();
    return d;
}
// Copy without hashing the source: admitted inputs are held by handles that deny writers, and every
// destination is read back and compared with the admitted SHA-256, so a source-side hash adds nothing.
std::uint64_t copy_stream(HANDLE source, const MapModPackageOptions &o, HANDLE output)
{
    seek(source, 0);
    Bytes buffer(1024 * 1024);
    std::uint64_t copied = 0;
    auto remaining = size(source);
    while (remaining)
    {
        cancelled(o);
        DWORD got{};
        auto want = static_cast<DWORD>(std::min<std::uint64_t>(remaining, buffer.size()));
        need(ReadFile(source, buffer.data(), want, &got, nullptr) && got == want, "Streaming packaging read failed");
        DWORD written{};
        need(WriteFile(output, buffer.data(), got, &written, nullptr) && written == got,
             "Streaming packaging copy failed");
        copied += got;
        remaining -= got;
    }
    return copied;
}
// True when both handles name the same file object (volume + 128-bit file id). False when the
// file system cannot report ids: callers then fall back to a content readback.
bool same_file_object(HANDLE a, HANDLE b)
{
    FILE_ID_INFO x{}, y{};
    return GetFileInformationByHandleEx(a, FileIdInfo, &x, sizeof(x)) &&
           GetFileInformationByHandleEx(b, FileIdInfo, &y, sizeof(y)) &&
           x.VolumeSerialNumber == y.VolumeSerialNumber && std::memcmp(&x.FileId, &y.FileId, sizeof(x.FileId)) == 0;
}
void rename_handle(HANDLE directory, HANDLE parent, const Path &to)
{
    auto name = to.filename().wstring();
    need(name.size() < 32767, "Packaging rename destination too long");
    Bytes memory(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(memory.data());
    info->ReplaceIfExists = FALSE; // Every publication/backup move stays in the same pinned parent. Native
    // FileRenameInformation with a simple name and NULL root resolves against
    // that object's existing parent (not the process working directory).
    (void)parent;
    info->RootDirectory = nullptr;
    info->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::copy(name.begin(), name.end(), info->FileName);
    using SetInformation = NTSTATUS(NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
    static const auto set_information = []() {
        auto proc = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile");
        need(proc != nullptr, "Windows NtSetInformationFile is unavailable");
        SetInformation fn{};
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }();
    IO_STATUS_BLOCK status{};
    auto result = set_information(directory, &status, info, static_cast<ULONG>(memory.size()),
                                  static_cast<FILE_INFORMATION_CLASS>(10));
    if (result < 0)
        throw Error("Atomic same-parent no-replace packaging rename failed (NTSTATUS " +
                    std::to_string(static_cast<ULONG>(result)) + ")");
}
// Move a pinned object into another pinned directory on the same volume (one plain component, no replace).
void move_handle_into(HANDLE object, HANDLE directory, const Path &leaf)
{
    auto name = leaf.wstring();
    need(!name.empty() && name.size() < 32767 && name.find_first_of(L"\\/:") == name.npos,
         "Unsafe packaging move name");
    Bytes memory(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(memory.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = directory;
    info->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::copy(name.begin(), name.end(), info->FileName);
    using SetInformation = NTSTATUS(NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
    static const auto set_information = []() {
        auto proc = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile");
        need(proc != nullptr, "Windows NtSetInformationFile is unavailable");
        SetInformation fn{};
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }();
    IO_STATUS_BLOCK status{};
    auto result = set_information(object, &status, info, static_cast<ULONG>(memory.size()),
                                  static_cast<FILE_INFORMATION_CLASS>(10));
    if (result < 0)
        throw Error("Packaging move into pinned directory failed (NTSTATUS " +
                    std::to_string(static_cast<ULONG>(result)) + ")");
}
// A folder name no other package of this or an earlier run uses.
Path unique_name(const char *prefix)
{
    static std::atomic_uint64_t serial{};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    return path_utf8(std::string(prefix) + std::to_string(stamp) + "-" + std::to_string(++serial));
}
}
// Rebuild backups live beside the mods folder, never inside it: the game would load a backup as a second mod
// with the same mod id. Sibling of the mods parent, so the move stays on the same volume.
Path map_mod_backup_root(const Path &mods_parent)
{
    auto above = mods_parent.parent_path();
    need(!above.empty() && above != mods_parent, "Mod parent has no containing folder for rebuild backups");
    return above / L"resource-map-mod-backups";
}
Path next_map_mod_backup(const Path &mods_parent)
{
    return map_mod_backup_root(mods_parent) / unique_name("resource-map-mod-backup-");
}
namespace
{
// True when the folder is a mod RUT built for this map and holds only the files its marker lists, at their listed
// sizes. Anything a user added, removed or resized makes it theirs.
bool untouched_map_mod(const Path &folder, std::string_view map_name)
{
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(folder / path_utf8(MapModReceipt::file))))
        return false;
    std::map<std::string, std::uint64_t> listed;
    {
        auto marker = open_file(folder / path_utf8(MapModReceipt::file));
        const auto previous = json(read(marker.get(), whole_file));
        if (text(previous, "schema") != MapModReceipt::schema || text(previous, "map") != map_name)
            return false;
        const auto files = previous.FindMember("files");
        if (files == previous.MemberEnd() || !files->value.IsArray())
            return false;
        for (const auto &file : files->value.GetArray())
        {
            if (!file.IsObject())
                return false;
            const auto bytes = file.FindMember("bytes");
            if (bytes == file.MemberEnd() || !bytes->value.IsUint64())
                return false;
            listed.emplace(lower(text(file, "path")), bytes->value.GetUint64());
        }
    }
    std::size_t found = 0;
    for (const auto &item : std::filesystem::recursive_directory_iterator(folder))
    {
        const auto attributes = GetFileAttributesW(item.path().c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
        if (attributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        const auto name = lower(path_text(item.path().lexically_relative(folder)));
        if (name == "resourcemapmod.json")
            continue;
        const auto row = listed.find(name);
        if (row == listed.end() || row->second != item.file_size())
            return false;
        ++found;
    }
    return found == listed.size();
}
// The published mod replaces every earlier build of the same map, so the backups older rebuilds left behind have
// nothing left to restore. Called only after publication.
void remove_superseded_backups(const Path &mods_parent, std::string_view map_name, std::vector<std::string> &warnings)
{
    const auto backups = map_mod_backup_root(mods_parent);
    for (const auto &folder : {backups, mods_parent})
    {
        std::error_code ec;
        std::vector<Path> old;
        for (std::filesystem::directory_iterator item(folder, ec), end; !ec && item != end; item.increment(ec))
            if (item->path().filename().wstring().starts_with(L"resource-map-mod-backup-"))
                old.push_back(item->path());
        for (const auto &path : old)
            try
            {
                const auto attributes = GetFileAttributesW(path.c_str());
                if (attributes == INVALID_FILE_ATTRIBUTES || !(attributes & FILE_ATTRIBUTE_DIRECTORY) ||
                    (attributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    continue;
                if (untouched_map_mod(path, map_name))
                    std::filesystem::remove_all(path);
            }
            catch (const std::exception &problem)
            {
                warnings.push_back("Old mod backup could not be removed from " + path_text(path) + ": " +
                                   problem.what());
            }
    }
    std::error_code ec;
    std::filesystem::remove(backups, ec); // only when empty
}
// Publish an immutable input as a hard link in the pinned staging directory: the package then
// shares the producer's bytes instead of writing a second copy. False when the volume refuses links.
bool link_handle(HANDLE source, HANDLE directory, const Path &leaf)
{
    auto name = leaf.wstring();
    need(!name.empty() && name.size() < 32767 && name.find_first_of(L"\\/:") == name.npos,
         "Unsafe packaging link name");
    Bytes memory(sizeof(FILE_RENAME_INFO) + name.size() * sizeof(wchar_t));
    auto *info = reinterpret_cast<FILE_RENAME_INFO *>(memory.data());
    info->ReplaceIfExists = FALSE;
    info->RootDirectory = directory;
    info->FileNameLength = static_cast<DWORD>(name.size() * sizeof(wchar_t));
    std::copy(name.begin(), name.end(), info->FileName);
    using SetInformation = NTSTATUS(NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, FILE_INFORMATION_CLASS);
    static const auto set_information = []() {
        auto proc = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtSetInformationFile");
        need(proc != nullptr, "Windows NtSetInformationFile is unavailable");
        SetInformation fn{};
        static_assert(sizeof(fn) == sizeof(proc));
        std::memcpy(&fn, &proc, sizeof(fn));
        return fn;
    }();
    IO_STATUS_BLOCK status{};
    return set_information(source, &status, info, static_cast<ULONG>(memory.size()),
                           static_cast<FILE_INFORMATION_CLASS>(11)) >= 0;
}
std::string safe_asset_name(const Path &p)
{
    auto name = path_text(p.filename());
    auto stem = path_text(p.stem());
    need(!name.empty() && name.size() <= 255 && path_text(checked_relative(name)) == name &&
             path_utf8(name).filename() == path_utf8(name) &&
             (lower(path_text(p.extension())) == ".rpak" || lower(path_text(p.extension())) == ".starpak"),
         "Curated assets must have safe RPAK/STARPAK basenames");
    return name;
}
struct Input
{
    Path path;
    Handle handle;
    Digest identity;
    std::string route;
};
void stream_file(HANDLE file)
{
    auto n = size(file);
    need(n >= 4104, "STARPAK size outside bounded native profile");
    auto h = part(file, 0, 8);
    need(integer(h, 0, 4) == 0x6b505253 && integer(h, 4, 4) == 1, "Expected native STARPAK v1 header");
    auto footer = part(file, n - 8, 8);
    auto count = integer(footer, 0, 8);
    need(count <= (n - 4104) / 16, "STARPAK footer table exceeds bounds");
    auto table = n - 8 - count * 16;
    std::uint64_t previous = 4096;
    for (std::uint64_t i = 0; i < count; ++i)
    {
        auto row = part(file, table + i * 16, 16);
        auto offset = integer(row, 0, 8), length = integer(row, 8, 8);
        need(offset >= previous && offset <= table && length > 0 && length <= table - offset,
             "Invalid/overlapping STARPAK stream range");
        previous = offset + length;
    }
}
// Rewrites the declared stream paths of a normalized RPAK8. `bound` returns the game-root-relative path for a
// declared path, or an empty string to keep that entry as declared.
Bytes rewrite_stream_paths(std::span<const std::uint8_t> source,
                           const std::function<std::string(const std::string &declared)> &bound)
{
    View v{source};
    v.require(0, 128);
    need(v.u32(0) == 0x6b615052 && v.u16(4) == 8 && v.u16(6) == 0 && v.u64(24) == source.size() &&
             v.u64(48) == source.size(),
         "Only normalized uncompressed isolated RPAK8 streaming tables can be relocated");
    const auto mandatory = std::size_t(v.u16(72)), optional = std::size_t(v.u16(74));
    v.require(128, mandatory + optional);
    auto rewrite = [&](std::size_t start, std::size_t count) {
        Bytes table;
        std::size_t at = start;
        while (at < start + count)
        {
            if (source[at] == 0)
            {
                need(start + count - at < 8 &&
                         std::all_of(
                             source.begin() + std::ptrdiff_t(at), source.begin() + std::ptrdiff_t(start + count),
                             [](auto value) { return value == 0; }),
                     "Invalid nonterminal/oversized stream path padding");
                break;
            }
            auto end = at;
            while (end < start + count && source[end])
                ++end;
            need(end > at && end < start + count, "Invalid embedded stream path");
            std::string old(source.begin() + at, source.begin() + end);
            auto next = bound(old);
            if (next.empty())
                next = old;
            need(table.size() + next.size() + 1 <= 32767, "Relocated stream path table exceeds native limit");
            table.insert(table.end(), next.begin(), next.end());
            table.push_back(0);
            at = end + 1;
        }
        return table;
    };
    auto first = rewrite(128, mandatory), second = rewrite(128 + mandatory, optional);
    Bytes result(source.begin(), source.begin() + 128);
    result.insert(result.end(), first.begin(), first.end());
    result.insert(result.end(), second.begin(), second.end());
    result.insert(result.end(), source.begin() + 128 + mandatory + optional, source.end());
    auto put = [&](std::size_t offset, std::uint64_t value, unsigned n) {
        for (unsigned i = 0; i < n; ++i)
            result[offset + i] = std::uint8_t(value >> (i * 8));
    };
    put(72, first.size(), 2);
    put(74, second.size(), 2);
    put(24, result.size(), 8);
    put(48, result.size(), 8);
    return result;
}
// Binds the isolation's own STARPAKs to the installed folder; a path of the game itself stays as declared.
Bytes relocate_isolated_stream_paths(std::span<const std::uint8_t> source, const std::string &root,
                                     const std::vector<OutputFile> &files)
{
    return rewrite_stream_paths(source, [&](const std::string &old) {
        auto path = checked_relative(old);
        if (std::none_of(files.begin(), files.end(),
                         [&](const OutputFile &file) { return lower(file.path) == lower(path_text(path.filename())); }))
            return std::string{};
        need(lower(path_text(path.extension())) == ".starpak", "Unexpected isolated streaming extension");
        return root + path_text(path.filename());
    });
}
// Lower-case file name of a declared stream path, whichever separator it uses.
std::string stream_path_key(std::string declared)
{
    std::replace(declared.begin(), declared.end(), '\\', '/');
    const auto slash = declared.rfind('/');
    return lower(slash == std::string::npos ? declared : declared.substr(slash + 1));
}
bool same_stream_path(std::string a, std::string b)
{
    std::replace(a.begin(), a.end(), '\\', '/');
    std::replace(b.begin(), b.end(), '\\', '/');
    return lower(a) == lower(b);
}
std::string stringify_package_json(const J &d)
{
    rapidjson::StringBuffer b;
    rapidjson::Writer<rapidjson::StringBuffer> w(b);
    d.Accept(w);
    return {b.GetString(), b.GetSize()};
}

}
std::vector<std::string> unresolved_mod_stream_paths(std::span<const std::uint8_t> rpak,
                                                     const std::map<std::string, std::string> &supplied)
{
    View v{rpak};
    v.require(0, 128);
    need(v.u32(0) == 0x6b615052 && v.u16(4) == 8, "Stream path audit needs an RPAK8");
    const auto count = std::size_t(v.u16(72)) + std::size_t(v.u16(74));
    v.require(128, count);
    std::vector<std::string> unresolved;
    for (std::size_t at = 128, end = 128 + count; at < end;)
    {
        auto stop = at;
        while (stop < end && rpak[stop])
            ++stop;
        if (stop > at)
        {
            std::string declared(rpak.begin() + std::ptrdiff_t(at), rpak.begin() + std::ptrdiff_t(stop));
            const auto found = supplied.find(stream_path_key(declared));
            if (found != supplied.end() && !same_stream_path(declared, found->second))
                unresolved.push_back(std::move(declared));
        }
        at = stop + 1;
    }
    return unresolved;
}
Bytes bind_mod_stream_paths(std::span<const std::uint8_t> rpak, const std::map<std::string, std::string> &supplied)
{
    return rewrite_stream_paths(rpak, [&](const std::string &declared) {
        const auto found = supplied.find(stream_path_key(declared));
        return found == supplied.end() ? std::string{} : found->second;
    });
}
namespace
{
struct SourceIsolationProof
{
    std::string map_scope, sha, identities, files;
};
// Entity partition minus AI navigation markers (only valid alongside an AI graph/NavMesh).
// Mirrors universal_map_source_package.py: drop each brace block whose classname is an AI marker,
// plus the whitespace that follows it.
// An empty TF2 inline separator still needs a distinct, inactive S3
// collision root. Admit only the exact append-only shape emitted by
// tfc_inline_brushes, with source bounds and a verified script binding.
static std::set<std::size_t> verify_separator_roots(const bsp::Container &before, const bsp::Container &after,
                                                    std::span<const std::uint8_t> source)
{
    const auto &masks = after.lumps[16].bytes;
    const auto &nodes = after.lumps[18].bytes;
    const auto &models = after.lumps[14].bytes;
    const auto oldMasks = before.lumps[16].bytes.size(), oldNodes = before.lumps[18].bytes.size(),
               oldModels = before.lumps[14].bytes.size();
    need(oldMasks && oldMasks % 4 == 0 && oldNodes && oldNodes % 64 == 0 && nodes.size() % 64 == 0 &&
             nodes.size() > oldNodes && oldModels && oldModels % 64 == 0 && models.size() % 64 == 0 &&
             models.size() >= oldModels && nodes.size() - oldNodes <= models.size() - oldModels &&
             before.lumps[19].bytes.size() % 4 == 0,
         "Invalid inline separator stream sizes");
    for (auto id : {16, 18, 19})
        need(!after.lumps[id].version && !after.lumps[id].four_cc, "Unsupported separator collision format");
    std::size_t zero = 0;
    while (zero < oldMasks && integer(masks, zero, 4))
        zero += 4;
    need(masks.size() == oldMasks + (zero == oldMasks ? 4 : 0) && integer(masks, zero, 4) == 0,
         "Separator requires exactly one reusable empty contents mask");
    constexpr std::size_t entry = 16 + 14 * 16;
    const auto offset = integer(source, entry, 4), length = integer(source, entry + 4, 4);
    need(integer(source, entry + 8, 8) == 0 && length % 32 == 0 && offset <= source.size() &&
             length <= source.size() - offset,
         "Unsupported source inline models");
    std::multiset<std::array<std::uint8_t, 24>> emptyBounds;
    for (std::size_t i = 32; i < length; i += 32)
        if (!integer(source, offset + i + 28, 4))
        {
            std::array<std::uint8_t, 24> bounds{};
            std::memcpy(bounds.data(), source.data() + offset + i, 24);
            emptyBounds.insert(bounds);
        }
    std::set<std::size_t> pending;
    for (std::size_t n = oldNodes, m = oldModels; n < nodes.size(); n += 64, m += 64)
    {
        for (unsigned j = 0; j < 48; j += 2)
            need(integer(nodes, n + j, 2) == (j % 16 < 8 ? 1u : 65535u), "Separator collision bounds must be inactive");
        need(integer(nodes, n + 48, 4) == zero / 4 && !integer(nodes, n + 52, 4) && integer(nodes, n + 56, 4) == 17 &&
                 integer(nodes, n + 60, 4) == 17,
             "Separator may not reference active collision");
        need(integer(models, m + 24, 4) == integer(models, 24, 4) + integer(models, 28, 4) &&
                 !integer(models, m + 28, 4) && integer(models, m + 32, 4) == n / 64 &&
                 integer(models, m + 36, 4) == before.lumps[19].bytes.size() / 4 &&
                 integer(models, m + 40, 4) == integer(models, 40, 4) && !integer(models, m + 44, 8) &&
                 !integer(models, m + 52, 8) &&
                 integer(models, m + 60, 4) == std::bit_cast<std::uint32_t>(1.0f / 65536),
             "Invalid inactive separator model");
        std::array<std::uint8_t, 24> bounds{};
        std::memcpy(bounds.data(), models.data() + m, 24);
        auto found = emptyBounds.find(bounds);
        need(found != emptyBounds.end(), "Separator bounds missing from empty TF2 models");
        emptyBounds.erase(found);
        pending.insert(m / 64);
    }
    return pending;
}
static void verify_separator_bindings(const Bytes &bytes, std::set<std::size_t> &pending)
{
    std::string_view input(reinterpret_cast<const char *>(bytes.data()), bytes.size());
    bool entity = false, brush = false, separator = false, collision = false;
    std::size_t model = 0;
    while (!input.empty())
    {
        auto end = input.find('\n');
        auto line = input.substr(0, end);
        if (line.ends_with('\r'))
            line.remove_suffix(1);
        if (line == "{")
        {
            entity = true;
            brush = separator = collision = false;
            model = 0;
        }
        else if (line == "}")
        {
            if (entity && brush && separator && collision)
                pending.erase(model);
            entity = false;
        }
        else if (line == "\"classname\" \"func_brush\"")
            brush = true;
        else if (line == "\"editorclass\" \"func_brush_navmesh_separator\"")
            separator = true;
        else if (line == "\"triangle_collision\" \"1\"")
            collision = true;
        else if (line.starts_with("\"model\" \"*") && line.ends_with('"') && line.size() > 11)
        {
            auto last = line.data() + line.size() - 1;
            auto result = std::from_chars(line.data() + 10, last, model);
            if (result.ec != std::errc{} || result.ptr != last)
                model = 0;
        }
        if (end == std::string_view::npos)
            break;
        input.remove_prefix(end + 1);
    }
}
static std::string sha_without_ai_markers(std::span<const std::uint8_t> in)
{
    auto ws = [](std::uint8_t c) {
        return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
    };
    auto low = [](std::uint8_t c) {
        return (c >= 'A' && c <= 'Z') ? std::uint8_t(c + 32) : c;
    };
    auto marker = [&](std::size_t b, std::size_t e) {
        static const std::string key = "\"classname\"";
        for (std::size_t i = b; i + key.size() <= e; ++i)
        {
            bool hit = true;
            for (std::size_t k = 0; k < key.size() && hit; ++k)
                hit = low(in[i + k]) == std::uint8_t(key[k]);
            if (!hit)
                continue;
            std::size_t j = i + key.size();
            if (j >= e || !ws(in[j]))
                continue;
            while (j < e && ws(in[j]))
                ++j;
            if (j >= e || in[j] != '"')
                continue;
            std::size_t v = ++j;
            while (j < e && in[j] != '"')
                ++j;
            if (j >= e)
                continue;
            std::string value;
            for (std::size_t k = v; k < j; ++k)
                value.push_back(char(low(in[k])));
            bool node = value.rfind("info_node", 0) == 0 && std::all_of(value.begin() + 9, value.end(), [](char c) {
                            return std::isalnum((unsigned char)c) || c == '_';
                        });
            if (node || value == "info_hint" || value == "ai_hint" || value == "traverse" ||
                value == "trigger_indoor_area")
                return true;
        }
        return false;
    };
    std::vector<std::uint8_t> out;
    out.reserve(in.size());
    std::size_t i = 0;
    while (i < in.size())
    {
        if (in[i] == '{')
        {
            std::size_t e = i + 1;
            while (e < in.size() && in[e] != '{' && in[e] != '}')
                ++e;
            if (e < in.size() && in[e] == '}' && marker(i, e))
            {
                i = e + 1;
                while (i < in.size() && ws(in[i]))
                    ++i;
                continue;
            }
        }
        out.push_back(in[i++]);
    }
    return sha256_hex(std::span<const std::uint8_t>(out.data(), out.size()));
}
struct SourceModProof
{
    bool active{}, source_sky_lighting{}, source_realtime_lighting{}, source_prop_lighting{};
    std::string profile_sha, source_sha, bsp_sha, isolation_sha, isolation_identities, isolation_files;
    std::map<std::string, std::string> sidecars;
    std::map<std::string, std::string> sidecars_without_ai;
    std::vector<std::pair<std::string, Path>> receipts;
    std::vector<SourceIsolationProof> additional;
    bool runtime_cubemaps{};
    std::string cube_contract_sha;
    Bytes cube_samples;
    std::string cube_vtf_route, cube_vtf_sha;
    std::uint64_t cube_vtf_bytes{};
    std::map<std::string, std::pair<std::uint64_t, std::string>> environment_vtf_files, color_correction_files;
    std::map<std::string, std::string> environment_sources; // private runtime name -> name in the source game
    std::string color_correction_sha;
};
// Re-inspects actual curated providers. A readiness JSON is lineage, never a
// substitute for native EFCT/material/texture/shader dependency validation.
void authored_particle_contract(const V &contract, const V &particle, const SourceModProof &source,
                                const Document &runtime, std::span<const Package> packages,
                                const std::map<std::string, std::size_t> &assets, std::vector<Input> &inputs,
                                const MapModPackageOptions &o, std::string_view mod_id,
                                std::vector<std::pair<std::string, Path>> &receipts,
                                std::map<std::string, Bytes> &relocated)
{
    need(source.active, "Authored source-particle providers require the pinned source-map profile");
    auto descriptor_metadata = [&](const V &descriptor, const std::string &route) {
        need(descriptor.IsObject(), "Authored particle lineage descriptor missing");
        auto path = std::filesystem::absolute(path_utf8(text(descriptor, "path"))).lexically_normal();
        plain_chain(path);
        auto handle = open_file(path);
        auto bytes = read(handle.get(), whole_file);
        need(sha256_hex(bytes) == text(descriptor, "sha256"), "Authored particle lineage file identity changed");
        receipts.emplace_back(route, path);
        return std::pair{json(bytes, whole_file), path};
    };
    auto metadata = [&](const char *key, const char *route) {
        need(contract.HasMember(key), "Authored particle lineage descriptor missing");
        return descriptor_metadata(contract[key], route);
    };
    auto [bundle, bundle_path] = metadata("source_particle_bundle", "source/particle-source-bundle.json");
    auto [readiness, readiness_path] = metadata("provider_readiness", "source/particle-provider-readiness.json");
    auto [material, material_path] = metadata("material_isolation_receipt", "source/particle-material-isolation.json");
    (void)bundle_path;
    (void)readiness_path;
    need(text(bundle, "schema") == "resource-source-particle-assets-v1" &&
             text(bundle, "source_sha256") == source.source_sha,
         "Authored particle bundle source/schema mismatch");
    need(text(readiness, "schema") == "resource-source-particle-provider-readiness-v1" &&
             text(readiness, "bundle_sha256") == text(contract["source_particle_bundle"], "sha256") &&
             text(readiness, "map") == o.map_name && text(readiness, "mod_id") == mod_id,
         "Particle readiness does not bind this exact source bundle/map/mod");
    need(bundle.HasMember("material_isolation") &&
             text(bundle["material_isolation"], "sha256") == text(contract["material_isolation_receipt"], "sha256"),
         "Particle material isolation differs from source bundle");
    need(contract.HasMember("files") && contract["files"].IsArray() && contract["files"].Size() > 0,
         "Authored particle file list missing");
    std::set<std::string> declared_files;
    for (const auto &file : contract["files"].GetArray())
    {
        const auto path = std::filesystem::absolute(path_utf8(text(file, "path"))).lexically_normal();
        const auto name = lower(safe_asset_name(path));
        need(declared_files.insert(name).second && assets.contains(name),
             "Particle file is duplicated or not explicitly curated");
        const auto &actual = inputs.at(assets.at(name));
        need(name == lower(safe_asset_name(actual.path)) && file.HasMember("bytes") && file["bytes"].IsUint64() &&
                 file["bytes"].GetUint64() == actual.identity.bytes && text(file, "sha256") == actual.identity.sha,
             "Authored particle package/companion differs from immutable curated input");
    }
    ParticlePrecachePlan plan;
    std::string why;
    if (!plan_particle_precache(runtime, o.map_name, mod_id, packages, plan, why))
        throw Error(why);
    need(plan.providers_ready && plan.precache_scripts_ready && plan.blockers.empty(),
         "Actual curated particle providers fail native dependency admission");
    auto guid = [](std::string value) {
        if (value.starts_with("0x"))
            value.erase(0, 2);
        need(!value.empty() && value.size() <= 16, "Particle GUID width invalid");
        std::uint64_t id{};
        auto parsed = std::from_chars(value.data(), value.data() + value.size(), id, 16);
        need(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(), "Particle GUID digits invalid");
        return id;
    };
    auto native_identity = [&](const V &identity) {
        const auto type = text(identity, "type");
        const auto id = guid(text(identity, "private_guid"));
        auto name = text(identity, "private_name");
        if (type == "shdr")
            name = "shader/0x" + hex64(id) + ".rpak";
        else if (type == "shds")
            name = "shaderset/0x" + hex64(id) + ".rpak";
        else if (type == "txtr")
            name = "texture/0x" + hex64(id) + ".rpak";
        else if (type == "txan")
            name = "txan/0x" + hex64(id);
        return std::pair{type, name};
    };
    std::map<std::uint64_t, std::pair<std::string, std::string>> shared_identities;
    std::set<std::string> provider_files = declared_files;
    if (contract.HasMember("shared_provider_receipts"))
    {
        need(contract["shared_provider_receipts"].IsArray(), "Shared particle providers must be a list");
        unsigned ordinal = 0;
        for (const auto &descriptor : contract["shared_provider_receipts"].GetArray())
        {
            const auto hash = text(descriptor, "sha256");
            bool approved = hash == source.isolation_sha;
            for (const auto &existing : source.additional)
                approved = approved || hash == existing.sha;
            need(approved, "Shared particle provider is not an already curated source-map isolation");
            auto [shared, path] = descriptor_metadata(descriptor, "source/particle-shared-provider-" +
                                                                      std::to_string(ordinal++) + ".json");
            need(text(shared, "schema") == "resource-map-asset-isolation-v1" && shared.HasMember("files") &&
                     shared["files"].IsArray() && shared.HasMember("identities") && shared["identities"].IsArray(),
                 "Shared particle provider receipt is incomplete");
            for (const auto &file : shared["files"].GetArray())
            {
                const auto name = lower(text(file, "path"));
                need(assets.contains(name), "Shared particle provider is absent from curated inputs");
                const auto &input = inputs.at(assets.at(name));
                need(file.HasMember("bytes") && file["bytes"].IsUint64() &&
                         file["bytes"].GetUint64() == input.identity.bytes &&
                         text(file, "sha256") == input.identity.sha,
                     "Shared particle provider bytes changed");
                provider_files.insert(name);
            }
            for (const auto &identity : shared["identities"].GetArray())
            {
                const auto id = guid(text(identity, "private_guid"));
                const auto expected = native_identity(identity);
                auto [found, inserted] = shared_identities.emplace(id, expected);
                need(inserted || found->second == expected, "Conflicting shared particle identities");
            }
        }
    }
    std::map<std::uint64_t, std::pair<std::string, std::string>> actual, declared;
    for (const auto &provider : plan.providers)
    {
        need(provider.package < packages.size(), "Particle native provider package index invalid");
        need(provider_files.contains(lower(safe_asset_name(packages[provider.package].path))),
             "Particle dependency comes from a package outside authored contract");
        need(actual.emplace(provider.guid, std::pair{provider.type, provider.name}).second,
             "Duplicate actual particle dependency");
    }
    need(particle.HasMember("providers") && particle["providers"].IsArray(), "Particle manifest lacks dependencies");
    for (const auto &provider : particle["providers"].GetArray())
        need(declared.emplace(guid(text(provider, "guid")), std::pair{text(provider, "type"), text(provider, "name")})
                 .second,
             "Duplicate particle manifest dependency");
    need(actual == declared, "Particle manifest dependency closure differs from actual native provider graph");
    need(bundle.HasMember("effects") && bundle["effects"].IsArray() && bundle["effects"].Size() > 0,
         "Authored particle effect list invalid");
    std::set<std::uint64_t> authored_effects;
    for (const auto &effect : bundle["effects"].GetArray())
    {
        const auto id = guid(text(effect, "guid"));
        const auto name = text(effect, "target_name");
        need(name.starts_with("mrvn/") && actual.contains(id) &&
                 actual.at(id) == std::pair{std::string("efct"), name} && authored_effects.insert(id).second,
             "Authored effect identity is not an exact private native EFCT provider");
    }
    need(bundle.HasMember("private_efct_package") && bundle["private_efct_package"].IsObject(),
         "Authored EFCT package receipt missing");
    const auto &effect_package = bundle["private_efct_package"];
    const auto effect_file = lower(safe_asset_name(path_utf8(text(effect_package, "output"))));
    need(declared_files.contains(effect_file) &&
             text(effect_package, "sha256") == inputs.at(assets.at(effect_file)).identity.sha,
         "Authored EFCT package bytes differ from bound native writer receipt");
    std::set<std::uint64_t> admitted = authored_effects;
    for (const auto &[id, expected] : shared_identities)
        if (actual.contains(id))
        {
            need(actual.at(id) == expected, "Shared particle dependency identity differs from curated source provider");
            admitted.insert(id);
        }
    std::vector<std::pair<rapidjson::Document, Path>> material_receipts;
    material_receipts.emplace_back(std::move(material), material_path);
    if (contract.HasMember("additional_material_isolation_receipts"))
    {
        const auto &descriptors = contract["additional_material_isolation_receipts"];
        need(descriptors.IsArray(), "Additional particle material providers must be a list");
        need(bundle.HasMember("additional_material_isolations") && bundle["additional_material_isolations"].IsArray() &&
                 bundle["additional_material_isolations"].Size() == descriptors.Size(),
             "Additional particle material lineage is incomplete");
        for (unsigned index = 0; index < descriptors.Size(); ++index)
        {
            need(text(descriptors[index], "sha256") == text(bundle["additional_material_isolations"][index], "sha256"),
                 "Additional particle material differs from source bundle");
            material_receipts.push_back(descriptor_metadata(
                descriptors[index], "source/particle-material-isolation-" + std::to_string(index + 1) + ".json"));
        }
    }
    unsigned material_ordinal = 0;
    for (auto &material_entry : material_receipts)
    {
        auto &material = material_entry.first;
        const auto &material_path = material_entry.second;
        MapAssetIsolationResult isolated;
        std::vector<StoragePtr> mappings;
        std::vector<std::string> hashes; // of the mapped files, taken when they were admitted
        isolated.receipt_json = stringify_package_json(material);
        need(text(material, "schema") == "resource-map-asset-isolation-v1" && material.HasMember("files") &&
                 material["files"].IsArray() && material["files"].Size() > 0 && material.HasMember("identities") &&
                 material["identities"].IsArray() && material["identities"].Size() > 0,
             "Particle material isolation collection invalid");
        const bool revised_material = material.HasMember("revision") && material["revision"].IsObject() &&
                                      text(material["revision"], "schema") == "resource-native-package-revision-v1";
        std::size_t reachable_material_assets = 0;
        std::set<std::uint64_t> private_material_assets;
        for (const auto &identity : material["identities"].GetArray())
        {
            MapAssetPrivateIdentity row;
            row.source_guid = guid(text(identity, "source_guid"));
            row.private_guid = guid(text(identity, "private_guid"));
            row.source_name = text(identity, "source_name");
            row.private_name = text(identity, "private_name");
            row.type = text(
                identity,
                // Unnamed native shader/texture headers expose a GUID-derived reader name; the typed isolation
                // validator below still binds the logical private name to this exact GUID and payload.
                "type");
            std::string native_name = row.private_name;
            if (row.type == "shdr")
                native_name = "shader/0x" + hex64(row.private_guid) + ".rpak";
            else if (row.type == "shds")
                native_name = "shaderset/0x" + hex64(row.private_guid) + ".rpak";
            else if (row.type == "txtr")
                native_name = "texture/0x" + hex64(row.private_guid) + ".rpak";
            else if (row.type == "txan")
                native_name = "txan/0x" + hex64(row.private_guid);
            need(private_material_assets.insert(row.private_guid).second, "Duplicate particle material identity");
            if (actual.contains(row.private_guid))
            {
                need(actual.at(row.private_guid) == std::pair{row.type, native_name},
                     "Particle material identity differs from actual dependency");
                ++reachable_material_assets;
            }
            else
                need(revised_material && (row.type == "shdr" || row.type == "shds"),
                     "Particle material identity is outside actual dependency closure");
            isolated.identities.push_back(std::move(row));
        }
        for (const auto &file : material["files"].GetArray())
        {
            const auto name = text(file, "path"), key = lower(name);
            need(checked_relative(name).filename() == path_utf8(name) && declared_files.contains(key),
                 "Particle isolated file is outside authored package list");
            auto &input = inputs.at(assets.at(key));
            isolated.files.push_back({name, {}});
            mappings.push_back(file_view(input.path));
            hashes.push_back(input.identity.sha);
        }
        if (!validate_map_asset_isolation(isolated, why, mappings, hashes))
            throw Error(why);
        for (const auto &identity : isolated.identities)
            if (actual.contains(identity.private_guid))
                admitted.insert(identity.private_guid);
        for (const auto &file : plan.files)
        {
            auto found =
                std::find_if(inputs.begin(), inputs.end(), [&](const auto &input) { return input.route == file.path; });
            need(found != inputs.end() && found->identity.sha == sha256_hex(file.bytes),
                 "Actual generated particle precache scripts differ from native plan");
        }
        isolated.files[0].bytes =
            relocate_isolated_stream_paths(mappings[0]->span(), std::string(RespawnModLayout::mods) + o.mod_folder +
                                                                    "/" + map_layout_folder("pakFolder"),
                                           isolated.files);
        for (std::size_t i = 0; i < isolated.files.size(); ++i)
        {
            auto &row = material["files"][unsigned(i)];
            if (i)
                continue; // STARPAK hashes and extents were verified and are unchanged.
            mappings[0].reset();
            const auto &file = isolated.files[i];
            row["bytes"].SetUint64(file.bytes.size());
            const auto &hash = hashes[i] = sha256_hex(file.bytes);
            row["sha256"].SetString(hash.c_str(), static_cast<rapidjson::SizeType>(hash.size()),
                                    material.GetAllocator());
        }
        isolated.receipt_json = stringify_package_json(material);
        if (!validate_map_asset_isolation(isolated, why, mappings, hashes))
            throw Error(why);
        const auto route = "source/particle-material-isolation" +
                           (material_ordinal ? "-" + std::to_string(material_ordinal) : std::string{}) +
                           "-runtime.json";
        ++material_ordinal;
        need(relocated.emplace("paks/Win64/" + isolated.files[0].path, std::move(isolated.files[0].bytes)).second,
             "Particle material stream relocation overlaps another provider");
        receipts.emplace_back(route, material_path);
        need(relocated.emplace(route, Bytes(isolated.receipt_json.begin(), isolated.receipt_json.end())).second,
             "Duplicate particle runtime isolation metadata");
    }
    need(actual.size() == admitted.size(),
         "Particle graph has a dependency outside authored effects, material or shared source-map closures");
}
SourceModProof source_mod_proof(const Path &profile_path)
{
    SourceModProof proof;
    if (profile_path.empty())
        return proof;
    auto load = [&](const Path &path, std::size_t maximum) {
        auto absolute = std::filesystem::absolute(path).lexically_normal();
        plain_chain(absolute);
        auto handle = open_file(absolute);
        return read(handle.get(), maximum);
    };
    auto profile_bytes = load(profile_path, whole_file);
    proof.profile_sha = sha256_hex(profile_bytes);
    auto profile = json(profile_bytes);
    need(text(profile, "schema") == "resource-source-map-test-profile-v1", "Unknown explicit source map test profile");
    proof.source_sha = text(profile, "source_sha256");
    need(proof.source_sha.size() == 64, "Source profile has no source BSP identity");
    auto metadata = [&](const char *name) {
        auto path = path_utf8(text(profile, name));
        auto bytes = load(path, whole_file);
        proof.receipts.push_back({std::string("source/") + name + ".json", path});
        return bytes;
    };
    auto scene_bytes = metadata("scene_receipt"), stage_bytes = metadata("collision_stage"),
         render_bytes = metadata("render_receipt"), material_bytes = metadata("material_bindings"),
         bootstrap_bytes = metadata("bootstrap_receipt"), serialization_bytes = metadata("serialization_receipt"),
         model_bytes = metadata("model_bindings"), isolation_bytes = metadata("isolation_receipt");
    auto scene = json(scene_bytes, whole_file), stage = json(stage_bytes), render = json(render_bytes),
         materials = json(material_bytes, whole_file), bootstrap = json(bootstrap_bytes, whole_file),
         serialization = json(serialization_bytes, whole_file), models = json(model_bytes, whole_file),
         isolation = json(isolation_bytes, whole_file);
    proof.source_prop_lighting = scene.HasMember("probe_lighting_profile") &&
                                 text(scene, "probe_lighting_profile") == "source-static-prop-probes-v1";
    if (proof.source_prop_lighting)
        need(profile.HasMember("allow_source_prop_lighting") && profile["allow_source_prop_lighting"].IsBool() &&
                 profile["allow_source_prop_lighting"].GetBool() && profile.HasMember("pinned_source_bsp"),
             "Source static-prop lighting requires explicit allow_source_prop_lighting and pinned source BSP");
    proof.source_realtime_lighting =
        render.HasMember("profile") && text(render, "profile") == "s3-source-realtime-lightmaps-analysis";
    proof.source_sky_lighting =
        proof.source_realtime_lighting ||
        (render.HasMember("profile") && text(render, "profile") == "s3-source-sky-lightmaps-only-analysis");
    if (proof.source_sky_lighting)
        need(profile.HasMember("source_lighting_mode") &&
                 text(profile, "source_lighting_mode") ==
                     (proof.source_realtime_lighting ? "source-realtime" : "source-sky-only") &&
                 profile.HasMember("pinned_source_bsp"),
             "Source lighting package requires its explicit transfer mode and pinned source BSP");
    need(text(scene, "schema") == "resource-source-scene-assembly-v1" &&
             text(scene, "source_sha256") == proof.source_sha &&
             text(stage, "schema") == "resource-map-workflow-stage-v1" && text(stage, "stage") == "apply-collision" &&
             text(stage, "source_sha256") == proof.source_sha,
         "Source scene/collision proof identities differ");
    need(stage.HasMember("native") && stage["native"].IsObject(), "Source collision native readback receipt absent");
    const auto &native = stage["native"];
    need(text(native, "schema") == "resource-world-collision-analysis-v1", "Source collision native profile differs");
    proof.bsp_sha = text(native, "sha256");
    need((text(render, "schema") == "resource-source-world-render-analysis-v1" ||
          (text(render, "schema") == "resource-source-world-native32-analysis-v1" &&
           (text(render, "profile") == "s3-source-linked-native32-wldc-fullbright-analysis-only" ||
            (profile.HasMember("pinned_source_bsp") &&
             (text(render, "profile") == "s3-source-classified-native32-special20-analysis-only" ||
              proof.source_sky_lighting))))) &&
             text(render, "source_sha256") == proof.source_sha &&
             text(scene, "render_sha256") == text(render, "sha256"),
         "Source render lineage differs");
    const auto material_sha = sha256_hex(material_bytes);
    need(text(scene, "material_receipt_sha256") == material_sha &&
             text(render, "material_receipt_sha256") == material_sha &&
             text(materials, "source_sha256") == proof.source_sha,
         "Source material receipt chain differs");
    SourceWorldRenderAdmission admission;
    std::string why;
    if (!load_source_world_render_admission(path_utf8(text(profile, "material_bindings")), proof.source_sha, admission,
                                            why))
        throw Error(why);
    need(text(scene, "bootstrap_receipt_sha256") == sha256_hex(bootstrap_bytes) &&
             text(bootstrap, "source_sha256") == proof.source_sha &&
             text(scene, "serialization_receipt_sha256") == sha256_hex(serialization_bytes) &&
             text(serialization, "source_sha256") == proof.source_sha &&
             text(scene, "bindings_sha256") == sha256_hex(model_bytes) &&
             text(models, "source_sha256") == proof.source_sha,
         "Source entity/model/prop proof chain differs");
    need(serialization.HasMember("source_render_subdivisions_preserved") &&
             serialization["source_render_subdivisions_preserved"].IsBool() &&
             serialization["source_render_subdivisions_preserved"].GetBool(),
         "Source mod requires explicit retained source prop render subdivisions");
    auto compact_value = [](const V &value) {
        rapidjson::StringBuffer buffer;
        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
        value.Accept(writer);
        return std::string(buffer.GetString(), buffer.GetSize());
    };
    need(isolation.HasMember("identities") && isolation.HasMember("files"), "Source asset identity closure missing");
    proof.isolation_identities = compact_value(isolation["identities"]);
    proof.isolation_files = compact_value(isolation["files"]);
    proof.isolation_sha = sha256_hex(isolation_bytes);
    need(materials.HasMember("private_package") && text(materials["private_package"], "sha256") == proof.isolation_sha,
         "Source private package differs from material binding closure");
    if (profile.HasMember("additional_isolation_receipts"))
    {
        const auto &extra = profile["additional_isolation_receipts"];
        need(extra.IsArray(), "Source profile additional isolated providers must be a list");
        std::set<std::string> scopes;
        for (const auto &item : extra.GetArray())
        {
            const auto scope = text(item, "map_scope");
            need(map_name(scope) && scopes.insert(scope).second, "Duplicate/invalid explicit isolation map scope");
            const auto path = path_utf8(text(item, "path"));
            const auto bytes = load(path, whole_file);
            auto package = json(bytes, whole_file);
            need(text(package, "schema") == "resource-map-asset-isolation-v1" && text(package, "map") == scope &&
                     package.HasMember("files") && package.HasMember("identities"),
                 "Additional isolated provider scope/schema differs");
            proof.additional.push_back(
                {scope, sha256_hex(bytes), compact_value(package["identities"]), compact_value(package["files"])});
            proof.receipts.push_back(
                {"source/additional-isolation-" + std::to_string(proof.additional.size()) + ".json", path});
        }
    }
    std::set<std::string> declared_packages{proof.isolation_sha};
    if (materials.HasMember("private_packages"))
    {
        const auto &packages = materials["private_packages"];
        need(packages.IsArray(), "Material provider package hashes must be a list");
        for (const auto &package : packages.GetArray())
            declared_packages.insert(text(package, "sha256"));
    } /* Model bindings declare their own isolated provider (model package); it closes additional providers too. */
    for (const char *key : {"private_package"})
    {
        if (models.HasMember(key) && models[key].IsObject())
            declared_packages.insert(text(models[key], "sha256"));
    }
    if (models.HasMember("private_packages") && models["private_packages"].IsArray())
    {
        for (const auto &package : models["private_packages"].GetArray())
            declared_packages.insert(text(package, "sha256"));
    }
    for (const auto &package : proof.additional)
        need(declared_packages.contains(package.sha),
             "Additional source isolated provider absent from material binding closure");
    need(declared_packages.size() == proof.additional.size() + 1,
         "Material package collection differs from explicit source profile providers");
    if (profile.HasMember("environment_asset_contract"))
    {
        auto contract_bytes = metadata("environment_asset_contract");
        auto contract = json(contract_bytes, whole_file);
        need(text(contract, "schema") == "resource-map-environment-assets-v1" &&
                 text(contract, "source_sha256") == proof.source_sha &&
                 text(contract, "map") == text(profile, "map_name"),
             "Environment assets differ from source map profile");
        need(contract.HasMember("isolation_receipt") && contract["isolation_receipt"].IsObject(),
             "Environment texture isolation is absent");
        const auto &descriptor = contract["isolation_receipt"];
        auto path = path_utf8(text(descriptor, "path"));
        const auto bytes = load(path, whole_file);
        need(sha256_hex(bytes) == text(descriptor, "sha256"), "Environment texture isolation changed");
        auto isolated = json(bytes, whole_file);
        need(text(isolated, "schema") == "resource-map-asset-isolation-v1" && map_name(text(isolated, "map")) &&
                 isolated.HasMember("identities") && isolated["identities"].IsArray() &&
                 isolated["identities"].Size() > 0 && isolated.HasMember("files"),
             "Invalid environment texture isolation");
        for (const auto &row : isolated["identities"].GetArray())
            need(text(row, "type") == "txtr", "Environment texture package contains unsupported asset type");
        proof.additional.push_back({text(isolated, "map"), sha256_hex(bytes), compact_value(isolated["identities"]),
                                    compact_value(isolated["files"])});
        proof.receipts.push_back({"source/environment-texture-isolation.json", path});
        if (contract.HasMember("bindings") && contract["bindings"].IsArray())
            for (const auto &row : contract["bindings"].GetArray())
                proof.environment_sources.emplace(lower(text(row, "target_runtime_name")),
                                                  text(row, "source_runtime_name"));
        if (profile.HasMember("environment_vtf_contract"))
        {
            auto vtf_bytes = metadata("environment_vtf_contract");
            auto vtf = json(vtf_bytes, whole_file);
            need(text(vtf, "schema") == "resource-map-environment-vtf-v1" &&
                     text(vtf, "map") == text(profile, "map_name") && text(vtf, "source_sha256") == proof.source_sha &&
                     vtf.HasMember("environment_assets") &&
                     text(vtf["environment_assets"], "sha256") == sha256_hex(contract_bytes),
                 "Environment VTF closure differs from actual source producer");
            need(vtf.HasMember("vtf_files") && vtf["vtf_files"].IsArray() && vtf["vtf_files"].Size() > 0 &&
                     contract.HasMember("bindings") && contract["bindings"].IsArray(),
                 "Environment VTF files or private texture bindings absent");
            std::uint64_t total_vtf_bytes = 0;
            for (const auto &file : vtf["vtf_files"].GetArray())
            {
                const V *binding = nullptr;
                for (const auto &row : contract["bindings"].GetArray())
                    if (text(row, "source_runtime_name") == text(file, "source_runtime_name") &&
                        text(row, "target_runtime_name") == text(file, "target_runtime_name") &&
                        text(row, "private_guid") == text(file, "private_guid"))
                    {
                        need(!binding, "Ambiguous environment VTF binding");
                        binding = &row;
                    }
                need(binding && binding->HasMember("source_vtf_sampling"),
                     "Environment VTF has no original source bytes");
                const auto route = text(file, "runtime_path"), sha = text(file, "sha256");
                need(route == "materials/" + text(*binding, "target_runtime_name") + ".vtf" &&
                         path_text(checked_relative(route)) == route &&
                         sha == text((*binding)["source_vtf_sampling"], "sha256"),
                     "Environment VTF runtime route or source hash differs");
                need(file.HasMember("bytes") && file["bytes"].IsUint64(), "Environment VTF byte count absent");
                auto size = file["bytes"].GetUint64();
                need(size >= 80 && size <= UINT64_MAX - total_vtf_bytes, "Environment VTF byte total overflows");
                total_vtf_bytes += size;
                need(proof.environment_vtf_files.emplace(route, std::pair{size, sha}).second,
                     "Duplicate environment VTF runtime route");
            }
        }
    }
    if (profile.HasMember("cubemap_assets_contract"))
    {
        const auto bytes = metadata("cubemap_assets_contract");
        proof.cube_contract_sha = sha256_hex(bytes);
        auto cube = json(bytes, whole_file);
        need(text(cube, "schema") == "resource-map-runtime-cubemaps-v1" &&
                 text(cube, "source_sha256") == proof.source_sha && text(cube, "map") == text(profile, "map_name") &&
                 profile.HasMember("cubemap_stage") && profile.HasMember("pinned_source_bsp"),
             "Runtime cubemap source/map/stage differs");
        proof.cube_samples = load(path_utf8(text(cube, "samples_file")), whole_file);
        need(!proof.cube_samples.empty() && proof.cube_samples.size() % 16 == 0 &&
                 sha256_hex(proof.cube_samples) == text(cube, "samples_sha256"),
             "Runtime cubemap sample bytes changed");
        // S3 resolves the samples' texture only as materials/maps/<map>/cubemaps.hdr.vtf (rsr/map_cubemap_vtf.hpp),
        // so samples are admitted only together with the source VTF contract.
        need(profile.HasMember("cubemap_vtf_contract") && cube.HasMember("source_vtf") &&
                 cube["source_vtf"].IsObject(),
             "Runtime cubemap samples need the source cubemaps.hdr.vtf they index");
        proof.runtime_cubemaps = true;
        {
            const auto vtf_bytes = metadata("cubemap_vtf_contract");
            auto vtf = json(vtf_bytes, whole_file);
            need(text(vtf, "schema") == "resource-map-runtime-cubemap-vtf-v1" &&
                     text(vtf, "map") == text(profile, "map_name") && text(vtf, "source_sha256") == proof.source_sha &&
                     vtf.HasMember("cubemap_assets") &&
                     text(vtf["cubemap_assets"], "sha256") == proof.cube_contract_sha && vtf.HasMember("vtf") &&
                     cube.HasMember("source_vtf"),
                 "Native cubemap VTF contract differs from genuine source asset");
            const auto &file = vtf["vtf"];
            proof.cube_vtf_route = text(file, "runtime_path");
            proof.cube_vtf_sha = text(file, "sha256");
            need(proof.cube_vtf_route == map_cubemap_vtf_route(text(profile, "map_name")) &&
                     proof.cube_vtf_sha == text(cube["source_vtf"], "sha256") && file.HasMember("bytes") &&
                     file["bytes"].IsUint64(),
                 "Native cubemap VTF path/hash differs from native consumer");
            proof.cube_vtf_bytes = file["bytes"].GetUint64();
            need(proof.cube_vtf_bytes >= 80, "Native cubemap VTF is smaller than a VTF header");
        }
    }
    auto mapped_input = [](const Path &path) {
        auto absolute = std::filesystem::absolute(path).lexically_normal();
        plain_chain(absolute);
        auto pinned = open_file(absolute);
        return file_view(absolute);
    };
    const auto scene_storage = mapped_input(path_utf8(text(profile, "scene_bsp"))),
               base_storage = mapped_input(path_utf8(text(stage, "base"))),
               packet_storage = mapped_input(path_utf8(text(stage, "packet"))),
               final_storage = mapped_input(path_utf8(text(native, "output")));
    const auto scene_bsp = scene_storage->span(), base_bytes = base_storage->span(), packet = packet_storage->span(),
               final_bytes = final_storage->span();
    need(sha256_hex(scene_bsp) == text(scene, "sha256") && sha256_hex(final_bytes) == proof.bsp_sha,
         "Scene/final collision BSP bytes changed after readback");
    bsp::Container source_scene, base, final, regenerated;
    if (!bsp::parse_container(scene_bsp, source_scene, why, bsp::ContainerProfilePolicy::source_analysis) ||
        !bsp::parse_container(base_bytes, base, why, bsp::ContainerProfilePolicy::source_analysis) ||
        !bsp::parse_container(final_bytes, final, why, bsp::ContainerProfilePolicy::source_analysis))
        throw Error(why);
    bsp::GeometryInfo geometry;
    SourceWorldRenderCategories categories;
    const bool classified = profile.HasMember("pinned_source_bsp");
    if (classified)
    {
        const auto source_storage = mapped_input(path_utf8(text(profile, "pinned_source_bsp")));
        const auto original_source = source_storage->span();
        if (proof.runtime_cubemaps)
        {
            const auto at = 16u + 42u * 16u;
            const auto offset = integer(original_source, at, 4), length = integer(original_source, at + 4, 4);
            need(integer(original_source, at + 8, 4) == 0 && integer(original_source, at + 12, 4) == 0 &&
                     offset <= original_source.size() && length <= original_source.size() - offset &&
                     length == proof.cube_samples.size() &&
                     std::equal(proof.cube_samples.begin(), proof.cube_samples.end(),
                                original_source.begin() + std::ptrdiff_t(offset)),
                 "Runtime cubemap samples differ from pinned source BSP");
        }
        const auto sky_material_path = path_utf8(text(profile, "material_bindings"));
        if (!verify_source_scene_categories(original_source, proof.source_sha, source_scene, geometry, categories, why,
                                            proof.source_sky_lighting ? &sky_material_path : nullptr, &admission))
            throw Error(why);
        if (!verify_source_scene_sky_bindings(path_utf8(text(profile, "material_bindings")), source_scene, categories,
                                              why))
            throw Error(why);
        if (proof.source_prop_lighting)
        {
            bsp::StaticPropDictionary props;
            if (!bsp::validate_static_prop_dictionary(source_scene.lumps[0x23].bytes, props, why,
                                                      bsp::StaticPropFormatPolicy::source_render_subdivisions))
                throw Error(why);
            need(serialization.HasMember("instances") && serialization["instances"].IsArray() &&
                     serialization["instances"].Size() == props.instances.size(),
                 "Source prop-lighting serialization row count differs");
            std::set<std::uint32_t> targets, ordinals;
            for (const auto &row : serialization["instances"].GetArray())
            {
                need(row.HasMember("target_ordinal") && row["target_ordinal"].IsUint() &&
                         row.HasMember("source_ordinal") && row["source_ordinal"].IsUint(),
                     "Source prop-lighting ordinal binding missing");
                const auto target = row["target_ordinal"].GetUint(), source = row["source_ordinal"].GetUint();
                need(target < props.instances.size() && targets.insert(target).second && ordinals.insert(source).second,
                     "Source prop-lighting ordinal binding is duplicated/outside serialized rows");
                props.instances[target].source_ordinal = source;
                props.instances[target].source_map_sha256 = proof.source_sha;
            }
            SourcePropLightingReport report;
            if (!validate_source_static_prop_lighting(original_source, proof.source_sha, props, source_scene, report,
                                                      why))
                throw Error(why);
        }
    }
    else if (!inspect_source_scene_render_geometry(source_scene, geometry, why))
        throw Error(why);
    if (!bsp::validate_hierarchical_world_visibility(
            geometry, final, why, bsp::StaticPropFormatPolicy::source_render_subdivisions,
            classified ? std::optional(categories.target_boundaries) : std::nullopt))
        throw Error(why);
    const std::set<unsigned> collision_owned{3, 14, 15, 16, 17, 18, 19};
    for (unsigned n = 0; n < 128; ++n)
        if (!collision_owned.contains(n))
            need(source_scene.lumps[n].bytes == base.lumps[n].bytes &&
                     source_scene.lumps[n].bytes == final.lumps[n].bytes,
                 "Collision assembly changed source scene render/entity/prop/spatial data");
    need(base.lumps[3].bytes == source_scene.lumps[3].bytes &&
             final.lumps[3].bytes.size() >= source_scene.lumps[3].bytes.size() &&
             std::equal(source_scene.lumps[3].bytes.begin(), source_scene.lumps[3].bytes.end(),
                        final.lumps[3].bytes.begin()),
         "Collision assembly changed rendered position prefix");
    bsp::IndependentCollisionInfo info;
    if (!bsp::apply_world_collision_packet(base, packet, proof.source_sha, regenerated, info, why))
        throw Error(why);
    Bytes regenerated_bytes;
    if (!bsp::encode_container(regenerated, regenerated_bytes, why, bsp::ContainerProfilePolicy::source_analysis))
        throw Error(why);
    need(sha256_hex(regenerated_bytes) == proof.bsp_sha, "Independent collision packet replay differs from final BSP");
    Document entities;
    const auto entity_text = text(bootstrap, "entity_text");
    need(sha256_hex(std::span(reinterpret_cast<const std::uint8_t *>(entity_text.data()), entity_text.size())) ==
             text(bootstrap, "entity_text_sha256"),
         "Bootstrap text hash differs");
    if (!parse(entity_text, entities, why))
        throw Error(why);
    bsp::Container expected_entities;
    std::vector<bsp::EntitySidecar> sidecars;
    if (!bsp::emit_entities(entities, expected_entities, sidecars, why))
        throw Error(why);
    need(expected_entities.lumps[0].bytes == final.lumps[0].bytes &&
             expected_entities.lumps[0x18].bytes == final.lumps[0x18].bytes,
         "Final BSP bootstrap differs from retained original spawn");
    for (const auto &row : sidecars)
    {
        proof.sidecars.emplace(row.suffix, sha256_hex(row.bytes));
        proof.sidecars_without_ai.emplace(
            row.suffix, sha_without_ai_markers(std::span<const std::uint8_t>(
                            reinterpret_cast<const std::uint8_t *>(row.bytes.data()), row.bytes.size())));
    }
    if (profile.HasMember("color_correction_contract"))
    {
        const auto bytes = metadata("color_correction_contract");
        proof.color_correction_sha = sha256_hex(bytes);
        auto control = json(bytes, whole_file);
        need(text(control, "schema") == "resource-map-source-color-correction-v1" &&
                 text(control, "source_sha256") == proof.source_sha && profile.HasMember("color_correction_stage"),
             "Color correction belongs to a different source map");
        need(control.HasMember("files") && control["files"].IsArray(), "Color-correction asset closure is invalid");
        for (const auto &row : control["files"].GetArray())
        {
            const auto route = text(row, "runtime_path");
            const bool hdr = route.ends_with(".raw_hdr");
            need(route.starts_with("materials/correction/") && (route.ends_with(".raw") || hdr) &&
                     path_text(checked_relative(route)) == route && row.HasMember("bytes") && row["bytes"].IsUint64(),
                 "Unsupported color-correction asset route");
            if (hdr)
                need(control.HasMember("controller") && control["controller"].IsObject() &&
                         text(control["controller"], "runtime_route") == "hdr33" &&
                         row["bytes"].GetUint64() == 4u + 33u * 33u * 33u * 4u,
                     "HDR color correction requires its native33-cube controller contract");
            const auto size = row["bytes"].GetUint64();
            need(size > 0 && proof.color_correction_files.emplace(route, std::pair{size, text(row, "sha256")}).second,
                 "Color-correction asset is empty or duplicated");
        }
    }
    auto extend_scene = [&](const char *key, const char *stage_name, const char *native_schema,
                            const std::set<unsigned> &owned, const std::set<unsigned> &append_only) {
        if (!profile.HasMember(key))
            return;
        auto environment_bytes = metadata(key);
        auto environment = json(environment_bytes);
        need(text(environment, "schema") == "resource-map-workflow-stage-v1" &&
                 text(environment, "stage") == stage_name && text(environment, "source_sha256") == proof.source_sha &&
                 text(environment, "input_sha256") == proof.bsp_sha,
             "Scene extension does not continue this source map result");
        need(environment.HasMember("native") && environment["native"].IsObject(),
             "Environment assembly output is absent");
        const auto &region = environment["native"];
        need(text(region, "schema") == native_schema, "Unknown source scene extension");
        if (std::string_view(key) == "cubemap_stage")
            need(proof.runtime_cubemaps && text(region, "cubemap_assets_sha256") == proof.cube_contract_sha,
                 "Runtime cubemap extension uses different source assets");
        if (std::string_view(key) == "color_correction_stage")
            need(!proof.color_correction_sha.empty() &&
                     text(region, "color_correction_sha256") == proof.color_correction_sha,
                 "Color correction stage uses different LUT controls");
        bsp::Container region_image;
        std::set<std::size_t> separator_models;
        if (owned.empty())
            need(text(region, "sha256") == proof.bsp_sha, "Sidecar-only extension changed compiled geometry");
        else
        {
            auto region_storage = mapped_input(path_utf8(text(region, "output")));
            auto region_bytes = region_storage->span();
            need(sha256_hex(region_bytes) == text(region, "sha256"), "Environment BSP changed after assembly");
            if (!bsp::parse_container(region_bytes, region_image, why, bsp::ContainerProfilePolicy::source_analysis))
                throw Error(why);
            for (unsigned id = 0; id < 128; ++id)
            {
                need(region_image.lumps[id].version == final.lumps[id].version &&
                         region_image.lumps[id].four_cc == final.lumps[id].four_cc,
                     "Scene extension changed an unrelated format descriptor");
                if (!owned.contains(id))
                // The game lump stores absolute file offsets; an extension that resizes earlier lumps relocates it
                // without changing its data. Compare offsets relative to the first entry.
                {
                    auto relative = [](std::vector<std::uint8_t> b) {
                        if (b.size() < 4)
                            return b;
                        std::uint32_t n;
                        std::memcpy(&n, b.data(), 4);
                        if (!n || n > 4096 || 4ull + 16ull * n > b.size())
                            return b;
                        std::uint32_t lo = UINT32_MAX;
                        for (std::uint32_t i = 0; i < n; ++i)
                        {
                            std::uint32_t o;
                            std::memcpy(&o, b.data() + 4 + i * 16 + 8, 4);
                            if (o)
                                lo = std::min(lo, o);
                        }
                        for (std::uint32_t i = 0; i < n; ++i)
                        {
                            std::uint32_t o;
                            std::memcpy(&o, b.data() + 4 + i * 16 + 8, 4);
                            if (o)
                            {
                                o -= lo;
                                std::memcpy(b.data() + 4 + i * 16 + 8, &o, 4);
                            }
                        }
                        return b;
                    };
                    need(id == 0x23 ? relative(region_image.lumps[id].bytes) == relative(final.lumps[id].bytes)
                                    : region_image.lumps[id].bytes == final.lumps[id].bytes,
                         "Scene extension changed nonowned data");
                }
            }
            for (unsigned id : append_only)
                need(region_image.lumps[id].bytes.size() >= final.lumps[id].bytes.size() &&
                         std::equal(final.lumps[id].bytes.begin(), final.lumps[id].bytes.end(),
                                    region_image.lumps[id].bytes.begin()),
                     "Scene extension changed an append-only stream prefix");
            if (std::string_view(key) == "entity_stage" &&
                (region_image.lumps[16].bytes.size() != final.lumps[16].bytes.size() ||
                 region_image.lumps[18].bytes.size() != final.lumps[18].bytes.size()))
            {
                need(classified, "Separator collision extension requires a pinned TF2 source");
                auto pinned = mapped_input(path_utf8(text(profile, "pinned_source_bsp")));
                need(sha256_hex(pinned->span()) == proof.source_sha, "Pinned separator source changed");
                separator_models = verify_separator_roots(final, region_image, pinned->span());
            }
        }
        need(region.HasMember("sidecars") && region["sidecars"].IsArray(), "Environment partition list is invalid");
        proof.sidecars.clear();
        for (const auto &row : region["sidecars"].GetArray())
        {
            const auto suffix = text(row, "suffix");
            need(suffix.size() > 5 && suffix.starts_with("_") && suffix.ends_with(".ent") &&
                     suffix.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", 1) == suffix.size() - 4,
                 "Unsupported environment partition suffix");
            auto path = path_utf8(text(row, "path"));
            const auto bytes = load(path, whole_file);
            const auto hash = sha256_hex(bytes);
            need(hash == text(row, "sha256") && proof.sidecars.emplace(suffix, hash).second,
                 "Environment partition is changed or duplicated");
            if (!separator_models.empty() && suffix == "_script.ent")
                verify_separator_bindings(bytes, separator_models);
            proof.sidecars_without_ai[suffix] = sha_without_ai_markers(
                std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(bytes.data()), bytes.size()));
            proof.receipts.push_back({std::string("source/") + key + suffix, path});
        }
        need(separator_models.empty(), "Unbound inline separator collision root");
        proof.bsp_sha = text(region, "sha256");
        if (!owned.empty())
            final = std::move(region_image);
    };
    extend_scene("environment_stage", "assemble-environment", "resource-source-environment-assembly-v1",
                 {0, 14, 18, 19, 24}, {14, 18, 19});
    extend_scene("sky_stage", "assemble-sky", "resource-source-sky-routing-v1",
                 {0,    0x01, 0x18, 0x25, 0x27, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f,
                  0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7b},
                 {0x01});
    extend_scene("cubemap_stage", "assemble-cubemaps", "resource-source-runtime-cubemaps-v1", {42}, {});
    if (proof.runtime_cubemaps)
        need(final.lumps[42].bytes == proof.cube_samples, "Final BSP runtime cubemap samples differ");
    extend_scene("audio_stage", "assemble-audio", "resource-source-audio-assembly-v1", {14, 24}, {14});
    extend_scene("particles_stage", "assemble-particles", "resource-source-particle-assembly-v1", {}, {});
    extend_scene("color_correction_stage", "assemble-color-correction", "resource-source-color-correction-assembly-v1",
                 {}, {});
    extend_scene("entity_stage", "assemble-entities", "resource-source-entity-assembly-v1", {0, 14, 16, 18, 24},
                 {14, 16, 18});
    proof.active = true;
    proof.receipts.push_back({"source/source-test-profile.json", profile_path});
    return proof;
}
}
std::string read_map_match_script(const std::filesystem::path &path)
{
    if (path.empty())
        throw Error("Supply a server match script");
    auto bytes = read_file(path);
    // No size or character-set cap: the script is spliced into generated source text, so only an embedded NUL
    // (which ends that text early) is refused.
    if (std::find(bytes.begin(), bytes.end(), std::uint8_t(0)) != bytes.end())
        throw Error("Server match script contains a NUL byte");
    std::string script(bytes.begin(), bytes.end());
    // The generated ModInit calls ReSourceMatchInit(); without it the mod's scripts would not compile.
    if (script.find("void function ReSourceMatchInit()") == std::string::npos)
        throw Error("Server script must define void function ReSourceMatchInit()");
    return script;
}
PluginState map_mod_file_plugin(const Path &mods_parent, const Path &game_folder)
{
    auto state = plugin_state(mods_parent, RpakOnlyMapsPlugin::file);
    if (!state.game.empty())
        return state;
    return plugin_state(game_folder.empty() ? map_live_game_folder(MapLiveTestSettings{}) : game_folder,
                        RpakOnlyMapsPlugin::file);
}
bool package_map_mod(const MapModPackageOptions &o, MapModPackageResult &out, std::string &error)
{
    MapModPackageResult result;
    error.clear();
    Handle stage_handle, target_handle, parent_handle, backup_handle;
    bool moved_old = false;
    try
    {
        cancelled(o);
        auto source_proof = source_mod_proof(o.source_analysis_profile);
        need(map_name(o.map_name), map_name_problem(o.map_name).empty() ? "Map name must be a plain non-device basename"
                                                                        : map_name_problem(o.map_name));
        // Path safety only: one Windows path component that is not a device name and cannot escape the parent.
        need(path_component(o.mod_folder), "Mod folder must be one plain folder name (no path separators, no "
                                           "reserved device name, no <>:\"|?* or control characters)");
        // Data adjusted on the way into the package is reported, never silently changed.
        std::vector<std::string> notes;
        auto candidate = std::filesystem::absolute(o.candidate_directory).lexically_normal(),
             parent = std::filesystem::absolute(o.destination_parent).lexically_normal();
        plain_chain(candidate);
        plain_chain(parent);
        candidate = std::filesystem::canonical(candidate);
        parent = std::filesystem::canonical(parent);
        need(std::filesystem::is_directory(candidate) && std::filesystem::is_directory(parent),
             "Candidate and mod parent must be existing directories");
        auto target = parent / path_utf8(o.mod_folder);
        result.output_directory = target;
        need(!inside(candidate, target) && !inside(target, candidate), "Candidate input and mod output overlap");
        auto candidate_handle = open_file(candidate, true);
        parent_handle = open_file(parent, true);
        std::vector<Handle> input_directories;
        auto immutable = [&](const Path &source) {
            plain_chain(source);
            if (inside(source, candidate))
                return beneath(candidate_handle.get(), source.lexically_relative(candidate), input_directories);
            auto directory = open_file(source.parent_path(), true);
            auto root = directory.get();
            input_directories.push_back(std::move(directory));
            return relative_file(root, source.filename());
        };
        std::vector<Input> inputs;
        std::set<std::string> routes, names;
        auto admit = [&](Path source, std::string route, bool defer_digest = false) {
            cancelled(o);
            plain_chain(source);
            source = std::filesystem::canonical(source);
            need(!inside(source, target), "Curated input resides inside mod output");
            need(routes.insert(lower(route)).second, "Duplicate case-insensitive packaged output route");
            Input in;
            in.path = source;
            in.handle = immutable(source);
            need(size(in.handle.get()) <= max_copy - result.copied_bytes, "Aggregate package inputs size overflow");
            if (defer_digest)
                in.identity.bytes = size(in.handle.get());
            else
                in.identity = digest(in.handle.get(), o, INVALID_HANDLE_VALUE, nullptr, INVALID_HANDLE_VALUE, true);
            result.copied_bytes += in.identity.bytes;
            in.route = std::move(route);
            inputs.push_back(std::move(in));
        };
        auto receipt_handle = relative_file(candidate_handle.get(), L"receipt.json");
        auto receipt_bytes = read(receipt_handle.get(), whole_file);
        auto receipt = json(receipt_bytes);
        need(text(receipt, "schema") ==
                     (source_proof.active ? "resource-source-map-bsp-candidate-v1" : "resource-map-bsp-candidate-v1") &&
                 text(receipt, "map") == o.map_name,
             "Candidate receipt schema/map does not match request");
        need(receipt.HasMember("files") && receipt["files"].IsArray(), "Candidate receipt file manifest is missing");
        bool bsp_found = false, source_found = false, particles = false, isolation = false, navigation = false,
             ai_graph = false;
        bsp::StaticPropDictionary packed_props;
        std::string partitions;
        auto mod_id = bsp::default_map_mod_id(o.map_name);
        std::set<std::string> mod_artifacts;
        std::set<std::string> ent_files, runtime_models, runtime_materials, runtime_environment_textures,
            runtime_sprites;
    AiSettingsRequests ai_settings;
    std::vector<Entity> color_corrections;
    const auto collect_runtime_assets = [&](const auto &entity) {
        ai_settings.collect(entity);
        if (entity.property("classname") == "color_correction" && !entity.property("filename").empty())
            color_corrections.push_back(entity);
        if (entity.property("classname") == "light_environment" && !entity.property("cloudmask").empty())
            runtime_environment_textures.insert(lower(entity.property("cloudmask")));
        for (auto &material : entity_previews::sprite_materials(entity))
            runtime_sprites.insert(std::move(material));
        auto model = entity.property("model");
        std::replace(model.begin(), model.end(), '\\', '/');
        if (!model.empty() && !model.starts_with("*"))
            runtime_models.insert(lower(model));
    };
        names.insert("receipt.json");
        // The generated-candidate owner is bookkeeping, not a mod artifact. Admit
        // only its exact bound identity; arbitrary unlisted files remain refused.
        if (source_proof.active && std::filesystem::exists(candidate / L".resource-generated-candidate.json"))
        {
            auto owner_handle = relative_file(candidate_handle.get(), L".resource-generated-candidate.json");
            auto owner = json(read(owner_handle.get(), whole_file), whole_file);
            need(text(owner, "schema") == "resource-generated-map-candidate-v1" &&
                     std::filesystem::equivalent(path_utf8(text(owner, "path")), candidate) &&
                     std::filesystem::equivalent(path_utf8(text(owner, "profile")), o.source_analysis_profile) &&
                     text(owner, "profile_sha256") == source_proof.profile_sha &&
                     text(owner, "receipt_sha256") == sha256_hex(receipt_bytes),
                 "Generated candidate ownership marker differs from this profile/receipt");
            names.insert(".resource-generated-candidate.json");
        }
        bsp::Container trigger_image;
        std::vector<bsp::EntitySidecar> trigger_sidecars;
        for (const auto &row : receipt["files"].GetArray())
        {
            auto name = text(row, "name");
            bool mod = name.starts_with("mod/");
            need(name.find_first_of("\\:") == std::string::npos && (mod || name.starts_with(o.map_name)) &&
                     names.insert(lower(name)).second,
                 "Unsafe/duplicate candidate filename");
            if (mod)
            {
                (void)checked_relative(name);
                mod_artifacts.insert(name);
                // Map scripts (map_scripts.hpp) live under vscripts/mp/levels/ and are admitted on their own.
                particles |= name == "mod/particle-precache.json" ||
                             (name.starts_with(std::string("mod/") + RespawnModLayout::vscripts) &&
                              !name.starts_with(std::string("mod/") + RespawnModLayout::vscripts + "mp/levels/"));
                isolation |=
                    name == "mod/asset-isolation.json" ||
                    (source_proof.active && name.starts_with("mod/asset-isolation-") && name.ends_with(".json"));
                navigation |= name == "mod/navmesh.json";
                ai_graph |= name == "mod/ai-graph.json" || name.starts_with("mod/" + map_layout_folder("aiGraph"));
            }
            bool source = name == o.map_name + ".rmap", bsp = name == o.map_name + ".bsp", ent = false,
                 preview = name == o.map_name + "_lighting_preview.json";
            ent = name.starts_with(o.map_name + "_") && name.size() > o.map_name.size() + 5 && name.ends_with(".ent") &&
                  name.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_", o.map_name.size() + 1) ==
                      name.size() - 4;
            need(source || bsp || ent || preview || mod, "Unrecognized file in candidate manifest");
            if (ent)
                ent_files.insert(name);
            need(row.HasMember("bytes") && row["bytes"].IsUint64(), "Candidate manifest byte count missing");
            admit(candidate / path_utf8(name), mod ? name.substr(4) : (source || preview ? "source/" : "maps/") + name,
                  true);
            need(inputs.back().identity.bytes == row["bytes"].GetUint64(),
                 "Candidate file does not match receipt size/CRC");
        }
        // Routes and immutable handles are pinned in receipt order. Workers each
        // own one handle. Keep readback and manifest checks serial.
        // SHA-256 runs through a file in order, 1 job per file. The CRC is taken in blocks beside it and joined.
        {
            struct Block
            {
                std::size_t input{}, offset{}, bytes{};
            };
            constexpr std::size_t block_bytes = std::size_t(4) << 20; // work per job, not a limit
            std::vector<Block> blocks;
            std::vector<StoragePtr> views(inputs.size());
            for (std::size_t i = 0; i < inputs.size(); ++i)
            {
                const auto bytes = static_cast<std::size_t>(inputs[i].identity.bytes);
                if (bytes)
                    views[i] = file_view(inputs[i].path);
                need(!bytes || views[i]->span().size() == bytes, "Candidate file changed while it was read");
                for (std::size_t at = 0; at < bytes; at += block_bytes)
                    blocks.push_back({i, at, std::min(block_bytes, bytes - at)});
            }
            std::vector<std::uint32_t> crcs(blocks.size());
            map_parallel_for(inputs.size() + blocks.size(), {}, [&](std::size_t i) {
                cancelled(o);
                if (i < inputs.size())
                {
                    inputs[i].identity = digest(inputs[i].handle.get(), o);
                    return;
                }
                const auto &block = blocks[i - inputs.size()];
                crcs[i - inputs.size()] = crc32_of(views[block.input]->span().subspan(block.offset, block.bytes));
            });
            for (std::size_t i = 0; i < blocks.size(); ++i)
            {
                auto &crc = inputs[blocks[i].input].identity.crc;
                crc = crc32_combine(crc, crcs[i], blocks[i].bytes);
            }
        }
        std::size_t candidate_index = 0;
        for (const auto &row : receipt["files"].GetArray())
        {
            const auto name = text(row, "name");
            const bool source = name == o.map_name + ".rmap", bsp = name == o.map_name + ".bsp",
                       ent = ent_files.contains(name);
            auto &input = inputs[candidate_index++];
            need(input.identity.bytes == row["bytes"].GetUint64() && crc_hex(input.identity.crc) == text(row, "crc32"),
                 "Candidate file does not match receipt size/CRC");
            if (bsp)
            {
                bsp::Container parsed;
                auto storage = file_view(input.path);
                auto bytes = storage->span();
                std::string why;
                if (source_proof.active)
                {
                    need(input.identity.sha == source_proof.bsp_sha,
                         "Source profile BSP differs from verified final readback");
                    need(bsp::parse_container(bytes, parsed, why, bsp::ContainerProfilePolicy::source_analysis), why);
                }
                else
                    need(bsp::parse_container(bytes, parsed, why) && bsp::validate_authored_candidate(parsed, why),
                         why);
                bsp::StaticPropDictionary static_props;
                need(bsp::validate_static_prop_dictionary(parsed.lumps[0x23].bytes, static_props, why,
                                                          source_proof.active
                                                              ? bsp::StaticPropFormatPolicy::source_render_subdivisions
                                                              : bsp::StaticPropFormatPolicy::opaque_authored),
                     why);
                if (source_proof.active)
                {
                    const auto &meshes = parsed.lumps[80].bytes;
                    const auto &samples = parsed.lumps[42].bytes;
                    need(meshes.size() % 28 == 0 && samples.size() % 16 == 0,
                         "Invalid world mesh or cubemap sample stride");
                    for (std::size_t p = 0; p < meshes.size(); p += 28)
                    {
                        const auto layer = meshes[p + 11];
                        if (layer == 0xff || (layer == 0 && samples.empty()))
                            continue;
                        need(layer < 64 && layer < samples.size() / 16,
                             "World mesh references missing runtime cubemap");
                    }
                }
                packed_props = static_props;
                for (const auto &prop : static_props.instances)
                    need(prop.cubemap == 0xffff || prop.cubemap < parsed.lumps[42].bytes.size() / 16,
                         "Static prop references missing runtime cubemap");
                for (const auto &model : static_props.models)
                    runtime_models.insert(lower(model));
                const auto &words = parsed.lumps[0x18].bytes;
                need(!words.empty() && words.back() == 0, "BSP entity partition text is unterminated");
                partitions.assign(words.begin(), words.end() - 1);
                const auto &texture_names = parsed.lumps[0x0f].bytes;
                std::size_t cursor = 0;
                while (cursor < texture_names.size())
                {
                    auto begin = cursor;
                    while (cursor < texture_names.size() && texture_names[cursor])
                        ++cursor;
                    need(cursor < texture_names.size(), "BSP texture name is unterminated");
                    std::string value(texture_names.begin() + std::ptrdiff_t(begin),
                                      texture_names.begin() + std::ptrdiff_t(cursor++));
                    std::replace(value.begin(), value.end(), '\\', '/');
                    runtime_materials.insert(lower(value));
                }
                // Entities of the BSP's own lump 0 load models and textures the same way sidecar entities do.
                const auto &own = parsed.lumps[0].bytes;
                const std::string_view text_body(reinterpret_cast<const char *>(own.data()), own.size());
                const auto body = text_body.substr(0, text_body.find('\0'));
                if (!body.empty())
                {
                    Document entities;
                    need(entity_output::parse_body(std::string(body), entities, why), why);
                    for (const auto &entity : entities.entities)
                        collect_runtime_assets(entity);
                }
                trigger_image = std::move(parsed);
                bsp_found = true;
            }
            if (ent)
            {
                if (source_proof.active)
                {
                    auto suffix = name.substr(o.map_name.size());
                    need(source_proof.sidecars.contains(suffix) &&
                             (source_proof.sidecars.at(suffix) == input.identity.sha ||
                              (!ai_graph && source_proof.sidecars_without_ai.contains(suffix) &&
                               source_proof.sidecars_without_ai.at(suffix) == input.identity.sha)),
                         "Source entity partition differs from original bootstrap");
                }
                auto payload = read(input.handle.get(), whole_file);
                trigger_sidecars.push_back({name, payload});
                // validate_trigger_sidecars compares the model count of authored maps with the BSP below. Shipped maps are
                // not held to it: 1 of them has a partition whose count differs from its BSP.
                const auto header = bsp::read_entity_partition_header(payload);
                need(header && payload.size() > header->bytes && payload.back() == 0 &&
                         std::find(payload.begin(), payload.end() - 1, 0) == payload.end() - 1,
                     "Entity file does not start with a header the game reads, or is not NUL terminated");
                Document entities;
                std::string why;
                std::string inspection = "{\n\"classname\" \"worldspawn\"\n}\n";
                inspection.append(reinterpret_cast<const char *>(payload.data() + header->bytes),
                                  payload.size() - header->bytes - 1);
                need(entity_output::parse_body(inspection, entities, why), why);
                for (std::size_t entity_index = 1; entity_index < entities.entities.size(); ++entity_index)
                {
                    auto &entity = entities.entities[entity_index];
                    need(entity.property("classname") != "worldspawn",
                         "Entity partition must not contain a real worldspawn");
                    collect_runtime_assets(entity);
                }
            }
            source_found |= source;
        }
        if (!source_proof.active)
        {
            std::string why;
            need(bsp::validate_trigger_sidecars(trigger_image, trigger_sidecars, why), why);
            need(validate_zipline_sidecars(trigger_sidecars, why), why);
            std::vector<std::pair<ObjectId, std::string>> sky_warnings;
            need(validate_projected_sky_runtime_entities(trigger_image, trigger_sidecars, why, &sky_warnings), why);
            for (auto &[object, text] : sky_warnings)
                notes.push_back("Sky entity " + std::to_string(object) + ": " + text);
        }
        need(bsp_found && (source_found || source_proof.active),
             "Candidate manifest requires matching BSP and source snapshot/profile");
        std::istringstream partition_tokens(partitions);
        std::string token;
        need(bool(partition_tokens >> token) && token == "01*", "Unsupported BSP entity partition version");
        while (partition_tokens >> token)
            need(ent_files.erase(o.map_name + "_" + token + ".ent") == 1,
                 "BSP references an absent or duplicate entity sidecar");
        need(ent_files.empty(), "Candidate includes an unreferenced entity sidecar");
        for (const auto &entry : std::filesystem::recursive_directory_iterator(candidate))
        {
            auto relative = lower(path_text(entry.path().lexically_relative(candidate)));
            auto attr = GetFileAttributesW(entry.path().c_str());
            need(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT),
                 "Candidate contains a reparse point");
            // Only what the build lists goes into the mod.
            if (!entry.is_directory() && !names.contains(relative))
                notes.push_back("Left out of the mod, because the build did not write it: " + relative);
        }
        admit(candidate / L"receipt.json", "source/candidate-receipt.json");
        for (const auto &[route, path] : source_proof.receipts)
            admit(path, route);
        std::shared_ptr<const GameStreams> game;
        try
        {
            game = game_streams_for(std::vector{o.destination_parent});
        }
        catch (const std::exception &problem)
        {
            notes.push_back(std::string("The game's streamed data could not be read: ") + problem.what());
        }
        std::map<std::string, std::size_t> assets;
        std::vector<std::string> rpaks;
        for (std::size_t i = 0; i < inputs.size(); ++i)
        {
            auto &input = inputs[i];
            if (input.route.starts_with(map_layout_folder("pakFolder")))
            {
                auto name = safe_asset_name(input.path);
                need(input.route == map_layout_folder("pakFolder") + name && assets.emplace(lower(name), i).second,
                     "Generated private package route is invalid/duplicate");
                if (lower(path_text(input.path.extension())) == ".rpak")
                    rpaks.push_back(name);
                else
                    stream_file(input.handle.get());
            }
        }
        // What a package is for is declared here, where it is added: a package RUT made for this map and one the user
        // adds to it load with the map, and only what every map needs is loaded on every map.
        std::vector<std::string> every_map_paks;
        auto added_assets = o.curated_assets;
        added_assets.insert(added_assets.end(), o.every_map_assets.begin(), o.every_map_assets.end());
        for (std::size_t added = 0; added < added_assets.size(); ++added)
        {
            auto path = added_assets[added];
            path = std::filesystem::absolute(path).lexically_normal();
            auto name = safe_asset_name(path);
            need(assets.emplace(lower(name), inputs.size()).second, "Duplicate curated asset basename");
            admit(path, map_layout_folder("pakFolder") + name);
            if (lower(path_text(path.extension())) == ".rpak")
            {
                rpaks.push_back(name);
                if (added >= o.curated_assets.size())
                {
                    need(lower(name) != lower(o.map_name + ".rpak"), "The map's own package cannot load on every map");
                    every_map_paks.push_back(name);
                }
            }
            else
                stream_file(inputs.back().handle.get());
        }
        bool runtime_cube_readback = false;
        // Candidate-generated map cubemap texture (editor env_cubemap capture or a supplied VTF), claimed by the
        // authored cubemap verification below.
        std::set<std::string> cube_mod_artifacts;
        std::vector<Package> particle_provider_packages;
        std::set<std::string> referenced;
        std::map<std::uint64_t, std::string> guids; // GUID to the package that holds it
        // Assets that keep their shipped name and GUID (sequences, compared models) may be in 2 isolated packages.
        // The packed copies must be equal, and the isolation receipts below must confirm each of them.
        std::multiset<std::uint64_t> repeated; // one entry for each extra copy
        const auto equal_copies = [&](const Package &package, const Asset &asset, const std::string &holder) {
            const auto other = open_rpak_mapped(inputs.at(assets.at(lower(holder))).path);
            const auto it = std::find_if(other.assets.begin(), other.assets.end(),
                                         [&](const Asset &x) { return x.guid == asset.guid; });
            if (it == other.assets.end() || it->type != asset.type || it->version != asset.version ||
                it->name != asset.name || string_to_guid(asset.name) != asset.guid)
                return false;
            if (asset.type != "aseq" && asset.type != "mdl_")
                return false;
            const auto content = [](const Package &p, const Asset &a) {
                return a.type == "aseq" ? export_sequence(p, a, {}) : export_model(p, a);
            };
            const auto one = content(package, asset), two = content(other, *it);
            return !one.files.empty() &&
                   std::equal(one.files.begin(), one.files.end(), two.files.begin(), two.files.end(),
                              [](const auto &x, const auto &y) { return x.path == y.path && x.bytes == y.bytes; });
        };
        for (const auto &name : rpaks)
        {
            auto &input = inputs.at(assets.at(lower(name)));
            namespace h = rpak_v8_header;
            auto header = part(input.handle.get(), 0, h::size);
            need(integer(header, h::magic, 4) == h::magic_value && integer(header, h::version, 2) == 8 &&
                     (integer(header, h::flags, 2) & ~1ull) == 0 && integer(header, h::patch_index, 2) == 0 &&
                     integer(header, h::compressed_size, 8) == input.identity.bytes &&
                     integer(header, h::decompressed_size, 8) == input.identity.bytes,
                 "Only normalized standalone S3v8 RPAKs are admitted; no implicit chains or decompression");
            auto asset_count = integer(header, h::asset_count, 4), segments = integer(header, h::segment_count, 2),
                 pages = integer(header, h::page_count, 2), pointers = integer(header, h::pointer_count, 4);
            need(asset_count > 0 && segments > 0 && pages > 0,
                 "Curated RPAK header declares no assets, segments or pages");
            auto asset_offset = h::size + integer(header, h::starpak_paths_size, 2) +
                                integer(header, h::opt_starpak_paths_size, 2) + segments * h::segment_entry +
                                pages * h::page_entry + pointers * h::pointer_entry;
            need(asset_offset <= input.identity.bytes &&
                     asset_count <= (input.identity.bytes - asset_offset) / h::asset_entry,
                 "Truncated RPAK asset table");
            auto package = open_rpak_mapped(input.path);
            need(package.version == 8 && whole_assets(package) == asset_count,
                 "Curated RPAK asset count changed after parser admission");
            require_resident_model_room(package.storage->span(), name);
            for (const auto &a : std::span(package.assets).first(whole_assets(package)))
                if (const auto [held, added] = guids.emplace(a.guid, name); !added)
                {
                    need(held->second != name && equal_copies(package, a, held->second),
                         "Duplicate asset GUID across curated packages; isolate/remap before packaging");
                    repeated.insert(a.guid);
                }
            for (const bool optional_paths : {false, true})
                for (auto name_ref : optional_paths ? package.optional_streaming_paths : package.streaming_paths)
                {
                    std::replace(name_ref.begin(), name_ref.end(), '\\', '/');
                    auto relative = checked_relative(name_ref);
                    auto basename = lower(path_text(relative.filename()));
                    auto prefix = lower(path_text(relative.parent_path()));
                    const bool supplied =
                        assets.contains(basename) &&
                        lower(path_text(inputs.at(assets.at(basename)).path.extension())) == ".starpak";
                    const bool installed_path =
                        supplied && same_stream_path(name_ref, std::string(RespawnModLayout::mods) + o.mod_folder +
                                                                   "/" + inputs.at(assets.at(basename)).route);
                    if (!supplied && game && game->find(name_ref, optional_paths))
                        continue; // the game always has this file
                    if (!(prefix.empty() || prefix == "paks/win64" || prefix == "win64" || installed_path) ||
                        !supplied)
                    {
                        // The RPAK keeps its reference; the game streams from it only if it has that file.
                        notes.push_back(name + " streams data from " + name_ref +
                                        ", which was not supplied; that streamed data loads only if the game "
                                        "already has the file.");
                        continue;
                    }
                    referenced.insert(basename);
                }
            if (particles)
                particle_provider_packages.push_back(std::move(package));
        }
        // The map cubemap texture is the candidate's materials/maps/<map>/cubemaps.hdr.vtf; lump 42 indexes its
        // frames, so their counts must agree.
        if (const auto cube_route = map_cubemap_vtf_route(o.map_name);
            !source_proof.active && mod_artifacts.contains("mod/" + cube_route))
        {
            const auto found = std::find_if(inputs.begin(), inputs.end(),
                                            [&](const auto &value) { return value.route == cube_route; });
            need(found != inputs.end(), "Declared candidate mod artifact is missing");
            const auto vtf = read(found->handle.get(), found->identity.bytes);
            MapCubemapVtfInfo cube_info;
            std::string cube_why;
            need(map_cubemap_vtf_inspect(vtf, cube_info, cube_why), cube_why);
            need(cube_info.frames == trigger_image.lumps[42].bytes.size() / 16,
                 "Map cubemap VTF differs from BSP samples");
            runtime_cube_readback = true;
            cube_mod_artifacts.insert("mod/" + cube_route);
        }
        // ReBuild emits one midpoint sample even without a reflection bake.
        // validate_authored_candidate has already checked the complete companion
        // group against the opaque geometry. Only this generated sample is
        // admitted without a captured texture; it gets one in the sky colour below.
        const bool default_cube =
            !source_proof.active && !runtime_cube_readback && !trigger_image.lumps[42].bytes.empty();
        if (default_cube)
        {
            // Lump 0x7C holds the opaque world vertices the sample is the midpoint of (rb_compile_lumps_s3.hpp).
            const View sample{trigger_image.lumps[42].bytes}, world{trigger_image.lumps[0x7c].bytes};
            need(sample.size() == 16 && sample.u32(12) == 0 && world.size() >= 12 && world.size() % 12 == 0,
                 "Supply the map cubemaps.hdr.vtf that matches the BSP cubemap samples");
            for (unsigned axis = 0; axis < 3; ++axis)
            {
                float lo = std::bit_cast<float>(world.u32(axis * 4)), hi = lo;
                for (std::size_t v = axis * 4; v < world.size(); v += 12)
                {
                    const auto x = std::bit_cast<float>(world.u32(v));
                    lo = std::min(lo, x);
                    hi = std::max(hi, x);
                }
                need(sample.u32(axis * 4) == static_cast<std::uint32_t>(std::lround((lo + hi) * .5)),
                     "Supply the map cubemaps.hdr.vtf that matches the BSP cubemap samples");
            }
        }
        // The files the game reads by name go in the map VPK, or in an RPAK of their own when the user chose that. The
        // game reads that RPAK only through the plugin, so without it the mod is refused, not built another way.
        const bool files_in_rpak = o.file_store == MapFileStore::rpak;
        if (files_in_rpak)
        {
            const auto problem = plugin_problem("A mod with its map files in RPAKs", RpakOnlyMapsPlugin::file,
                                                map_mod_file_plugin(parent, o.game_folder));
            need(problem.empty(), problem);
        }
        const std::string file_package = files_in_rpak ? "files package of the map" : "map VPK";
        // Textures the game reads by name from this map's VPK or files package. Without them the map renders with the engine's error
        // texture: a missing cloud mask turns every sun-lit surface magenta.
        std::set<std::string> required_map_textures;
        for (const auto &authored_name : runtime_environment_textures)
        {
            auto name = authored_name;
            std::replace(name.begin(), name.end(), '\\', '/');
            const auto route = "materials/" + name + ".vtf";
            need(path_text(checked_relative(route)) == route,
                 "The cloudmask key of light_environment is not a texture name: " + authored_name);
            if (!required_map_textures.insert(route).second || routes.contains(route))
                continue;
            const auto original = source_proof.environment_sources.find(authored_name);
            InstalledVpkTexture texture;
            std::string why;
            need(resolve_installed_vpk_texture(
                     original == source_proof.environment_sources.end() ? name : original->second,
                     {parent.parent_path()}, target, texture, why),
                 "The light_environment cloud mask \"" + authored_name + "\" cannot be put in the " + file_package + ": " + why +
                     ". Select a game folder that has it in Settings, or clear the cloudmask key.");
            admit(texture.file, route);
            notes.push_back("The cloud mask " + authored_name + " was copied from " +
                            path_text(texture.origin.filename()) + " into the " + file_package + ".");
        }
        // Sprite materials the game loads for the entities, with their textures. A material the game cannot find is
        // replaced by its native error material, which has 0 frames: a beam then divides by 0 and the game stops.
        if (rb_entity_schema_s3().empty())
            notes.push_back("The entity classes of the game could not be read, so the materials of beams and spotlights "
                            "were not checked: " +
                            std::string(rb_entity_schema_error_s3()));
        for (const auto &name : runtime_sprites)
        {
            const auto route = "materials/" + name + ".vmt";
            need(path_text(checked_relative(route)) == route, "An entity names a sprite that is no material name: " + name);
            if (routes.contains(route))
            {
                required_map_textures.insert(route);
                continue;
            }
            InstalledVpkMaterial material;
            std::string why;
            const bool found = resolve_installed_vpk_material(name, {parent.parent_path()}, target, material, why);
            if (!found)
                material = placeholder_sprite_material(name);
            for (const auto &file : material.files)
                if (required_map_textures.insert(lower(file.route)).second && !routes.contains(lower(file.route)))
                    admit(file.file, file.route);
            if (found)
                notes.push_back("The sprite material " + name + " was copied from " +
                                path_text(material.files.front().origin.filename()) + " into the map VPK.");
            else
                notes.push_back("Warning: the sprite material " + name +
                                " shows as plain white, because it was not found: " + why);
            for (const auto &missing : material.missing)
                notes.push_back("Warning: the sprite material " + name + " lacks a file: " + missing);
        }
        // Sprite materials the game loads for the entities, with their textures. A material the game cannot find is
        // replaced by its native error material, which has 0 frames: a beam then divides by 0 and the game stops.
        if (rb_entity_schema_s3().empty())
            notes.push_back("The entity classes of the game could not be read, so the materials of beams and spotlights "
                            "were not checked: " +
                            std::string(rb_entity_schema_error_s3()));
        for (const auto &name : runtime_sprites)
        {
            const auto route = "materials/" + name + ".vmt";
            need(path_text(checked_relative(route)) == route, "An entity names a sprite that is no material name: " + name);
            if (routes.contains(route))
            {
                required_map_textures.insert(route);
                continue;
            }
            InstalledVpkMaterial material;
            std::string why;
            const bool found = resolve_installed_vpk_material(name, {parent.parent_path()}, target, material, why);
            if (!found)
                material = placeholder_sprite_material(name);
            for (const auto &file : material.files)
                if (required_map_textures.insert(lower(file.route)).second && !routes.contains(lower(file.route)))
                    admit(file.file, file.route);
            if (found)
                notes.push_back("The sprite material " + name + " was copied from " +
                                path_text(material.files.front().origin.filename()) + " into the map VPK.");
            else
                notes.push_back("Warning: the sprite material " + name +
                                " shows as plain white, because it was not found: " + why);
            for (const auto &missing : material.missing)
                notes.push_back("Warning: the sprite material " + name + " lacks a file: " + missing);
        }
        // Color correction files the map names, which the game reads loose: edited colors are made here from the keys
        // of their entity, other files are copied from the game folder or the mod that has them.
        std::map<std::string, std::pair<std::string, Bytes>> color_correction_files; // by lower-case route
        for (const auto &entity : color_corrections)
        {
            std::string route;
            try
            {
                route = color_lut::route(entity.property("filename"));
            }
            catch (const Error &error)
            {
                if (color_lut::graded(entity))
                    throw;
                notes.push_back(std::string(error.what()) + ". Its file was not added to the mod.");
                continue;
            }
            if (routes.contains(lower(route)))
                continue;
            const auto bytes = color_lut::entity_file(entity, [&](const std::string &name) {
                for (const auto &input : inputs)
                    if (lower(input.route) == lower(name))
                        return Bytes(read(input.handle.get(), max_copy));
                const auto loose = color_lut::find_loose(parent.parent_path(), name);
                return loose.empty() ? Bytes{} : Bytes(read_file(loose));
            });
            if (bytes.empty())
            {
                notes.push_back("The color correction file " + route +
                                " is not in the game folder or an installed mod, so its colors will not show.");
                continue;
            }
            const auto made = color_correction_files.emplace(lower(route), std::pair{route, bytes});
            need(made.second || made.first->second.second == bytes,
                 "2 color_correction entities give different colors to " + route + ". Give 1 of them another filename.");
        }
        // NPC settings the map changes: the installed game's own files with the requested keys, in the map VPK or files package only.
        std::set<std::string> required_ai_settings;
        for (const auto &file :
             build_ai_settings(ai_settings, {parent.parent_path(), map_live_game_folder(MapLiveTestSettings{})}))
        {
            admit(cache_map_file(file.bytes, "map-aisettings", ".txt"), file.route);
            required_ai_settings.insert(lower(file.route));
            notes.push_back(file.note);
        }
        const auto cube_texture_route = lower(map_cubemap_vtf_route(o.map_name));
        const bool cube_texture_missing =
            !trigger_image.lumps[42].bytes.empty() && !routes.contains(cube_texture_route);
        if (!trigger_image.lumps[42].bytes.empty())
            required_map_textures.insert(cube_texture_route);
        if (cube_texture_missing)
        {
            Bytes vtf;
            std::string why;
            need(map_cubemap_vtf_from_sky(trigger_image.lumps[0x2a].bytes, trigger_image.lumps[0x65].bytes,
                                          trigger_image.lumps[0x68].bytes, trigger_image.lumps[0x36].bytes,
                                          MapCubemapOptions{}.resolution, vtf, why),
                 "The map cubemap texture cannot be made: " + why);
            admit(cache_map_texture(vtf), map_cubemap_vtf_route(o.map_name));
        }
        for (const auto &[name, index] : assets)
            if (lower(path_text(inputs[index].path.extension())) == ".starpak")
                if (!referenced.contains(name))
                    notes.push_back(name + " is packaged but no supplied RPAK references it; the game will not read "
                                           "it unless an RPAK it already loads does.");
        auto candidate_input = [&](std::string_view route) -> Input & {
            auto it =
                std::find_if(inputs.begin(), inputs.end(), [&](const auto &value) { return value.route == route; });
            need(it != inputs.end(), "Declared candidate mod artifact is missing");
            return *it;
        };
        std::set<std::string> admitted_mod_artifacts;
        std::map<std::string, Bytes> relocated_outputs;
        for (const auto &route : cube_mod_artifacts)
            if (mod_artifacts.contains(route))
                admitted_mod_artifacts.insert(route);
        if (mod_artifacts.contains("mod/scripts/soundscapes_" + o.map_name + ".txt"))
        {
            need(!source_proof.active, "Custom soundscapes require an authored map snapshot");
            auto snapshot = read(candidate_input("source/" + o.map_name + ".rmap").handle.get(), map_project_max_bytes);
            Document authored;
            std::string why;
            need(parse_project({reinterpret_cast<const char *>(snapshot.data()), snapshot.size()}, authored, why), why);
            for (const auto &[path, body] : audio_zones::compile(authored, o.map_name))
            {
                auto bytes = read(candidate_input(path).handle.get(), body.size());
                need(bytes.size() == body.size() && std::equal(bytes.begin(), bytes.end(), body.begin()),
                     "Soundscape file differs from authored definitions");
                admitted_mod_artifacts.insert("mod/" + path);
            }
        }
        PlacePlan places; // the map's scripts tell the game about them; their table goes in <map>_places.rpak
        if (mod_artifacts.contains("mod/scripts/levels/" + o.map_name + ".rson"))
        {
            // Map scripts: every file must equal what the authored snapshot compiles to (map_scripts.hpp).
            need(!source_proof.active, "Map scripts require an authored map snapshot");
            auto snapshot = read(candidate_input("source/" + o.map_name + ".rmap").handle.get(), map_project_max_bytes);
            Document authored;
            std::string why;
            need(parse_project({reinterpret_cast<const char *>(snapshot.data()), snapshot.size()}, authored, why), why);
            places = plan_places(authored, authored.scripts);
            for (const auto &file : map_scripts::compile(authored, o.map_name))
            {
                const auto bytes = read(candidate_input(file.path).handle.get(), whole_file);
                const std::string_view packed{reinterpret_cast<const char *>(bytes.data()), bytes.size()};
                if (packed != file.text)
                {
                    const auto [at, other] = std::mismatch(packed.begin(), packed.end(), file.text.begin(), file.text.end());
                    const auto line = [](std::string_view text, std::size_t offset) {
                        const auto begin = offset ? text.rfind('\n', offset - 1) + 1 : 0;
                        return std::string(text.substr(begin, text.find('\n', offset) - begin));
                    };
                    throw std::runtime_error("Map script differs from the authored project: " + file.path + " line " +
                                             std::to_string(1 + std::count(packed.begin(), at, '\n')) + ": \"" +
                                             line(packed, std::size_t(at - packed.begin())) + "\", the project gives \"" +
                                             line(file.text, std::size_t(other - file.text.begin())) + "\"");
                }
                need(admitted_mod_artifacts.insert("mod/" + file.path).second, "Map script claimed twice");
                // A scene creates its actors by model name, so a packed model only a script names is in use too.
                for (const auto &literal : map_scripts::script_literals(file.text))
                    if (lower(literal).ends_with(".rmdl"))
                        runtime_models.insert(lower(literal));
            }
        }
        // Names and RUI data of static props, for maps/<map>_props.rson in the level package.
        std::vector<StaticPropRuiRow> prop_rui;
        if (!source_proof.active && !packed_props.instances.empty())
        {
            const auto snapshot =
                read(candidate_input("source/" + o.map_name + ".rmap").handle.get(), map_project_max_bytes);
            const std::string_view project{reinterpret_cast<const char *>(snapshot.data()), snapshot.size()};
            if (project.find("script_name") != project.npos || project.find(map_scripts::prop_rui_key) != project.npos)
            {
                Document authored;
                std::string why;
                need(parse_project(project, authored, why), why);
                prop_rui = static_prop_rui_rows(authored, packed_props, result.warnings);
            }
        }
        std::set<std::string> isolated_runtime_names;
        std::map<std::string, std::string> isolated_private_names; // name to its source, empty for a private identity
        if (isolation)
        {
            for (std::size_t isolation_index = 0; isolation_index <= source_proof.additional.size(); ++isolation_index)
            {
                const auto manifest_route = isolation_index
                                                ? "asset-isolation-" + std::to_string(isolation_index) + ".json"
                                                : std::string("asset-isolation.json");
                const auto *extra = isolation_index ? &source_proof.additional[isolation_index - 1] : nullptr;
                const auto expected_scope = extra ? extra->map_scope : o.map_name;
                auto &manifest_input = candidate_input(manifest_route);
                auto manifest_bytes = read(manifest_input.handle.get(), whole_file);
                auto manifest = json(manifest_bytes, whole_file);
                need(text(manifest, "map") == expected_scope &&
                         text(manifest, "schema") == "resource-map-asset-isolation-v1",
                     "Private asset isolation metadata scope mismatch");
                if (source_proof.active)
                {
                    need(text(manifest, "source_isolation_sha256") == (extra ? extra->sha : source_proof.isolation_sha),
                         "Source asset receipt lineage differs");
                    auto compact = [](const V &value) {
                        rapidjson::StringBuffer buffer;
                        rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                        value.Accept(writer);
                        return std::string(buffer.GetString(), buffer.GetSize());
                    };
                    need(manifest.HasMember("identities") && manifest.HasMember("files") &&
                             compact(manifest["identities"]) ==
                                 (extra ? extra->identities : source_proof.isolation_identities) &&
                             compact(manifest["files"]) == (extra ? extra->files : source_proof.isolation_files),
                         "Source asset private identity/file closure changed");
                }
                need(manifest.HasMember("files") && manifest["files"].IsArray() && manifest["files"].Size() > 0 &&
                         manifest.HasMember("identities") && manifest["identities"].IsArray() &&
                         manifest["identities"].Size() > 0,
                     "Private isolation file/identity list missing");
                MapAssetIsolationResult isolated;
                std::vector<StoragePtr> mappings;
                std::vector<std::string> hashes; // of the mapped files, taken when they were admitted
                isolated.receipt_json.assign(manifest_bytes.begin(), manifest_bytes.end());
                auto hex = [](const std::string &value) {
                    need(value.size() == 16, "Invalid private isolation GUID width");
                    std::uint64_t number{};
                    auto parsed = std::from_chars(value.data(), value.data() + value.size(), number, 16);
                    need(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(),
                         "Invalid private isolation GUID digits");
                    return number;
                };
                for (auto &file : manifest["files"].GetArray())
                {
                    auto name = text(file, "path");
                    need(checked_relative(name).filename() == path_utf8(name),
                         "Private isolation file path must be a basename");
                    auto route = map_layout_folder("pakFolder") + name;
                    auto &source = candidate_input(route);
                    isolated.files.push_back({name, {}});
                    mappings.push_back(file_view(source.path));
                    hashes.push_back(source.identity.sha);
                    need(admitted_mod_artifacts.insert("mod/" + route).second, "Duplicate private isolation output");
                }
                for (auto &identity : manifest["identities"].GetArray())
                {
                    MapAssetPrivateIdentity row;
                    row.source_guid = hex(text(identity, "source_guid"));
                    row.private_guid = hex(text(identity, "private_guid"));
                    row.source_name = text(identity, "source_name");
                    row.private_name = text(identity, "private_name");
                    row.type = text(identity, "type");
                    isolated.identities.push_back(std::move(row));
                }
                std::string why;
                need(validate_map_asset_isolation(isolated, why, mappings, hashes), why);
                need(manifest.HasMember("runtime_references") && manifest["runtime_references"].IsArray() &&
                         manifest["runtime_references"].Size() > 0,
                     "Private isolation runtime reference manifest missing");
                std::set<std::string> private_names;
                for (std::size_t i = 0; i < isolated.identities.size(); ++i)
                {
                    const auto &identity = isolated.identities[i];
                    // The validator above ties a kept GUID to its shipped name, and each package lists it once.
                    const auto shipped = identity.private_guid == identity.source_guid
                                             ? identity.type + ":" + identity.private_name + ":" +
                                                   text(manifest["identities"][unsigned(i)], "source_sha256")
                                             : std::string();
                    const auto [held, added] = isolated_private_names.emplace(lower(identity.private_name), shipped);
                    need(added || (!shipped.empty() && held->second == shipped),
                         "Duplicate private asset name across isolated providers");
                    if (!added)
                    {
                        const auto copy = repeated.find(identity.private_guid);
                        need(copy != repeated.end(), "Isolated asset copies were not compared");
                        repeated.erase(copy);
                    }
                    private_names.insert(identity.private_name);
                }
                for (auto &reference : manifest["runtime_references"].GetArray())
                {
                    auto kind = text(reference, "kind"), name = text(reference, "private_name"),
                         runtime = text(reference, "runtime_name");
                    need(private_names.contains(name) &&
                             isolated_runtime_names.insert(kind + ":" + lower(runtime)).second,
                         "Isolated runtime reference lacks a unique private definition");
                    if (kind == "model")
                        need(runtime == name && runtime_models.contains(lower(runtime)),
                             ("No map entity or static prop uses the isolated model " + runtime).c_str());
                    else if (kind == "environment-texture")
                        need(name == "texture/" + runtime + ".rpak" &&
                                 runtime_environment_textures.contains(lower(runtime)),
                             "Environment entities do not use the isolated texture identity");
                    else
                    {
                        need(kind == "world-material" && name == "material/" + runtime + ".rpak" &&
                                 runtime_materials.contains(lower(runtime)),
                             "BSP texture data does not use the isolated material identity");
                    }
                }
                // The native streaming loader uses CreateFileA directly. Mod search paths
                // cannot resolve a bare STARPAK name; bind it to the selected installed folder.
                const auto stream_root =
                    std::string(RespawnModLayout::mods) + o.mod_folder + "/" + map_layout_folder("pakFolder");
                isolated.files[0].bytes =
                    relocate_isolated_stream_paths(mappings[0]->span(), stream_root, isolated.files);
                for (std::size_t i = 0; i < isolated.files.size(); ++i)
                {
                    auto &row = manifest["files"][unsigned(i)];
                    if (i)
                        continue; // STARPAK hashes and extents were verified and are unchanged.
                    mappings[0].reset();
                    const auto &file = isolated.files[i];
                    row["bytes"].SetUint64(file.bytes.size());
                    const auto &hash = hashes[i] = sha256_hex(file.bytes);
                    row["sha256"].SetString(hash.c_str(), static_cast<rapidjson::SizeType>(hash.size()),
                                            manifest.GetAllocator());
                }
                isolated.receipt_json = stringify_package_json(manifest);
                need(validate_map_asset_isolation(isolated, why, mappings, hashes), why);
                relocated_outputs.emplace("paks/Win64/" + isolated.files[0].path, std::move(isolated.files[0].bytes));
                relocated_outputs.emplace(manifest_route,
                                          Bytes(isolated.receipt_json.begin(), isolated.receipt_json.end()));
                admitted_mod_artifacts.insert("mod/" + manifest_route);
            }
        }
        need(repeated.empty(), "Duplicate asset GUID across curated packages; isolate/remap before packaging");
        for (const auto &[route, expected] : source_proof.color_correction_files)
        {
            auto &source = candidate_input(route);
            need(source.identity.bytes == expected.first && source.identity.sha == expected.second,
                 "Color-correction LUT differs from selected source bytes");
            need(admitted_mod_artifacts.insert("mod/" + route).second, "Color-correction LUT was claimed twice");
        }
        for (const auto &[route, expected] : source_proof.environment_vtf_files)
        {
            auto &source = candidate_input(route);
            need(source.identity.bytes == expected.first && source.identity.sha == expected.second,
                 "Environment native VTF differs from original source bytes");
            need(admitted_mod_artifacts.insert("mod/" + route).second, "Environment native VTF was claimed twice");
        }
        if (source_proof.runtime_cubemaps)
        {
            auto &source = candidate_input(source_proof.cube_vtf_route);
            need(source.identity.bytes == source_proof.cube_vtf_bytes &&
                     source.identity.sha == source_proof.cube_vtf_sha,
                 "Native cubemap VTF differs from genuine source bytes");
            // VTF header: magic, then the frame count at +24; the samples index the frames.
            const auto vtf = part(source.handle.get(), 0, 26);
            need(integer(vtf, 0, 4) == 0x00465456 && integer(vtf, 24, 2) == source_proof.cube_samples.size() / 16,
                 "Native cubemap VTF cube count differs from the BSP samples");
            need(admitted_mod_artifacts.insert("mod/" + source_proof.cube_vtf_route).second,
                 "Native cubemap VTF was claimed twice");
        }
        if (navigation)
        {
            auto &input = candidate_input("navmesh.json");
            auto manifest = json(read(input.handle.get(), whole_file));
            need(text(manifest, "schema") == "resource-map-navmesh-v1" && text(manifest, "map") == o.map_name &&
                     manifest.HasMember("hulls") && manifest["hulls"].IsArray() && manifest["hulls"].Size() > 0 &&
                     manifest["hulls"].Size() <= map_navmesh_hull_specs().size(),
                 "Navigation artifact metadata is invalid/out of scope");
            for (auto &row : manifest["hulls"].GetArray())
            {
                auto hull = text(row, "hull");
                const auto specs = map_navmesh_hull_specs();
                need(
                    std::any_of(specs.begin(), specs.end(), [&](const NavHullSpec &spec) { return spec.name == hull; }),
                    "Unknown generated navigation hull");
                auto route = map_layout_path("navmesh", o.map_name, hull);
                auto &source = candidate_input(route);
                need(row.HasMember("bytes") && row["bytes"].IsUint64() &&
                         row["bytes"].GetUint64() == source.identity.bytes,
                     "Navigation artifact size differs from manifest");
                auto payload = read(source.handle.get(), max_copy);
                NavHullOutput parsed;
                std::string why;
                need(validate_map_navmesh(payload, parsed, why, o.cancel), why);
                need(parsed.name == hull, "Navigation artifact native hull differs from manifest");
                need(admitted_mod_artifacts.insert("mod/" + route).second, "Duplicate navigation artifact");
            }
            admitted_mod_artifacts.insert("mod/navmesh.json");
        }
        {
            std::string engine_entities, why;
            need(bsp::assemble_candidate_ai_graph_entities(trigger_image, trigger_sidecars, engine_entities, why), why);
            Document runtime_entities;
            need(entity_output::parse_body(engine_entities, runtime_entities, why), why);
            bool requires_graph = false;
            for (const auto &entity : runtime_entities.entities)
            {
                auto kind = lower(entity.property("classname"));
                requires_graph |= kind.starts_with("info_node") || kind == "info_hint" || kind == "traverse" ||
                                  kind == "trigger_indoor_area";
            }
            if (!navigation)
                for (const auto &entity : runtime_entities.entities)
                    if (const auto kind = lower(entity.property("classname")); npc_actor_class(kind))
                    {
                        notes.push_back("The map has NPCs (" + kind +
                                        ") but no NavMesh was built, so they cannot walk. Fix: build the map again "
                                        "with NavMesh generation.");
                        break;
                    }
            if (requires_graph && !ai_graph)
                notes.push_back("The map has AI node/hint entities but no generated AI graph or NavMesh; AI that "
                                "needs them will not path on this map.");
        }
        if (ai_graph)
        {
            need(navigation, "AI graph package requires matching generated navigation");
            auto &metadata = candidate_input("ai-graph.json");
            auto graph_manifest = json(read(metadata.handle.get(), whole_file));
            auto number = [&](const char *key) {
                need(graph_manifest.HasMember(key) && graph_manifest[key].IsUint(),
                     "AI graph manifest unsigned field missing");
                return graph_manifest[key].GetUint();
            };
            auto checksum = [&](const char *key) {
                auto value = text(graph_manifest, key);
                need(value.size() == 8, "AI graph CRC field width invalid");
                std::uint32_t result{};
                auto parsed = std::from_chars(value.data(), value.data() + value.size(), result, 16);
                need(parsed.ec == std::errc{} && parsed.ptr == value.data() + value.size(),
                     "AI graph CRC field is not hexadecimal");
                return result;
            };
            auto graph_route = map_layout_path("aiGraph", o.map_name),
                 large_route = map_ai_graph_navmesh_path(o.map_name);
            need(text(graph_manifest, "schema") == "resource-map-ai-graph-v1" &&
                     text(graph_manifest, "map") == o.map_name && text(graph_manifest, "graph") == graph_route &&
                     text(graph_manifest, "large_navmesh") == large_route && number("version") == 57 &&
                     number("map_revision") == trigger_image.map_revision,
                 "AI graph manifest scope or native version/revision mismatch");
            need(graph_manifest.HasMember("engine_ready") && graph_manifest["engine_ready"].IsBool() &&
                     !graph_manifest["engine_ready"].GetBool(),
                 "AI graph manifest cannot claim game acceptance");
            auto &source = candidate_input(graph_route);
            need(graph_manifest.HasMember("bytes") && graph_manifest["bytes"].IsUint64() &&
                     graph_manifest["bytes"].GetUint64() == source.identity.bytes &&
                     text(graph_manifest, "crc32") == crc_hex(source.identity.crc),
                 "AI graph bytes differ from authoritative candidate graph receipt");
            bsp::CandidateAiGraphOutput graph;
            graph.bytes = read(source.handle.get(), whole_file);
            graph.profile = text(graph_manifest, "profile");
            graph.nodes = number("nodes");
            graph.hints = number("hints");
            if (graph_manifest.HasMember("links"))
                graph.links = number("links");
            if (graph_manifest.HasMember("traverses"))
                graph.traverses = number("traverses");
            graph.map_files_crc = checksum("map_files_crc");
            graph.navmesh_crc = checksum("navmesh_crc");
            bsp::CandidateNavmeshOutput navigation_input;
            navigation_input.files.push_back({large_route, read(candidate_input(large_route).handle.get(), max_copy)});
            navigation_input.hulls = 1;
            std::string why;
            need(bsp::validate_candidate_ai_graph(trigger_image, trigger_sidecars, navigation_input, o.map_name, graph,
                                                  why, o.cancel),
                 why);
            need(admitted_mod_artifacts.insert("mod/ai-graph.json").second &&
                     admitted_mod_artifacts.insert("mod/" + graph_route).second,
                 "Duplicate AI graph package output");
        }
        if (particles)
        {
            std::set<std::string> expected{"mod/particle-precache.json",
                                           std::string("mod/") + RespawnModLayout::vscripts + "scripts.rson",
                                           std::string("mod/") + RespawnModLayout::vscripts +
                                               particle_precache_script_filename(mod_id, o.map_name)};
            for (const auto &file : expected)
                need(mod_artifacts.contains(file) && admitted_mod_artifacts.insert(file).second,
                     "Candidate particle script is absent/duplicate");
            auto find_input = [&](std::string_view route) -> Input & {
                auto it =
                    std::find_if(inputs.begin(), inputs.end(), [&](const auto &value) { return value.route == route; });
                need(it != inputs.end(), "Particle artifact is absent from candidate inputs");
                return *it;
            };
            auto particle = json(read(find_input("particle-precache.json").handle.get(), whole_file), whole_file);
            need(text(particle, "schema") == "resource-map-particle-precache-v1" &&
                     text(particle, "map") == o.map_name && text(particle, "mod_id") == mod_id,
                 "Particle precache metadata map/SDK callback mod ID mismatch");
            // The scripts must exist; incomplete providers only withhold the affected effects' precache calls.
            need(particle.HasMember("precache_scripts_ready") && particle["precache_scripts_ready"].IsBool() &&
                     particle["precache_scripts_ready"].GetBool(),
                 "Particle precache scripts were not generated");
            need(particle.HasMember("blockers") && particle["blockers"].IsArray(), "Particle plan blocker list missing");
            for (const auto &blocker : particle["blockers"].GetArray())
                if (blocker.IsString())
                    notes.push_back(std::string("Particle provider problem (affected effects are not precached): ") +
                                    blocker.GetString());
            need(particle.HasMember("files") && particle["files"].IsArray() && particle["files"].Size() == 2,
                 "Particle script identity manifest is missing");
            std::set<std::string> checked;
            for (const auto &file : particle["files"].GetArray())
            {
                auto route = text(file, "path");
                auto &source = find_input(route);
                need(checked.insert(route).second && file.HasMember("bytes") && file["bytes"].IsUint64() &&
                         file["bytes"].GetUint64() == source.identity.bytes &&
                         text(file, "sha256") == source.identity.sha,
                     "Particle script differs from source provider manifest");
            }
            // Source precache was produced before the match script was selected.
            // Recompose only from a byte-verified generated plan, preserving all requests.
            if (source_proof.active && !o.match_script.empty())
            {
                ParticlePrecachePlan plan;
                plan.map_name = o.map_name;
                plan.mod_id = mod_id;
                need(particle.HasMember("models") && particle["models"].IsArray() && particle.HasMember("effects") &&
                         particle["effects"].IsArray(),
                     "Missing precache requests");
                for (const auto &model : particle["models"].GetArray())
                {
                    need(model.IsString(), "Invalid precache model");
                    plan.models.emplace_back(model.GetString(), model.GetStringLength());
                }
                for (const auto &effect : particle["effects"].GetArray())
                {
                    need(effect.IsObject() && effect.HasMember("server_precache") &&
                             effect["server_precache"].IsBool() && effect.HasMember("client_precache") &&
                             effect["client_precache"].IsBool(),
                         "Invalid precache realms");
                    plan.effects.push_back({text(effect, "name"),
                                            {},
                                            effect["server_precache"].GetBool(),
                                            effect["client_precache"].GetBool()});
                    // Manifests written before per-effect withholding precache every effect.
                    if (effect.HasMember("precached"))
                    {
                        need(effect["precached"].IsBool(), "Invalid precache flag");
                        plan.effects.back().precached = effect["precached"].GetBool();
                    }
                }
                compose_mod_scripts(plan, {});
                for (const auto &file : plan.files)
                    need(sha256_hex(file.bytes) == find_input(file.path).identity.sha,
                         "Unexpected source precache script");
                compose_mod_scripts(plan, o.match_script);
                for (const auto &file : plan.files)
                {
                    for (auto &row : particle["files"].GetArray())
                        if (text(row, "path") == file.path)
                        {
                            auto hash = sha256_hex(file.bytes);
                            row["sha256"].SetString(hash.c_str(), particle.GetAllocator());
                            row["bytes"].SetUint64(file.bytes.size());
                        }
                    relocated_outputs.emplace(file.path, file.bytes);
                }
                auto updated = stringify_package_json(particle);
                relocated_outputs.emplace("particle-precache.json", Bytes(updated.begin(), updated.end()));
            }
            if (o.particle_residency_contract.empty())
                notes.push_back("No particle residency contract was supplied, so it is unverified that the game has "
                                "every particle provider loaded on this map; effects whose providers are absent "
                                "will not show.");
            else
            {
            auto contract_path = std::filesystem::absolute(o.particle_residency_contract).lexically_normal();
            plain_chain(contract_path);
            auto contract_handle = immutable(contract_path);
            auto contract = json(read(contract_handle.get(), whole_file));
            need(text(contract, "schema") == "resource-map-particle-residency-v1" &&
                     text(contract, "map") == o.map_name && text(contract, "mod_id") == mod_id,
                 "Particle residency contract scope does not match map/mod");
            const auto residency_mode = text(contract, "mode");
            if (residency_mode == "known-resident")
            {
                need(contract.HasMember("caller_attested") && contract["caller_attested"].IsBool() &&
                         contract["caller_attested"].GetBool(),
                     "Known-resident contract requires explicit caller attestation");
            }
            else
            {
                need(residency_mode == "authored-private-packages", "Unsupported particle residency mode");
                std::string engine_text, why;
                if (!bsp::assemble_candidate_ai_graph_entities(trigger_image, trigger_sidecars, engine_text, why))
                    throw Error(why);
                Document runtime;
                if (!entity_output::parse_body(engine_text, runtime, why))
                    throw Error(why);
                std::vector<std::pair<std::string, Path>> particle_receipts;
                authored_particle_contract(
                    contract, particle, source_proof, runtime, particle_provider_packages, assets, inputs, o, mod_id,
                    particle_receipts,
                    // Mark only the provider files just admitted through exact typed/native closure, not arbitrary
                    // candidate assets.
                    relocated_outputs);
                for (const auto &file : contract["files"].GetArray())
                {
                    const auto key = lower(safe_asset_name(path_utf8(text(file, "path"))));
                    const auto route = "mod/" + inputs.at(assets.at(key)).route;
                    need(mod_artifacts.contains(route) && admitted_mod_artifacts.insert(route).second,
                         "Authored particle provider artifact is absent or already claimed");
                }
                for (const auto &[route, path] : particle_receipts)
                    admit(path, route);
            }
            need(contract.HasMember("provider_guids") && contract["provider_guids"].IsArray(),
                 "Particle residency GUID set missing");
            std::set<std::string> resident;
            for (const auto &id : contract["provider_guids"].GetArray())
            {
                need(id.IsString() && id.GetStringLength() == 16, "Invalid known-resident GUID");
                std::string value(id.GetString(), id.GetStringLength());
                for (unsigned char c : value)
                    need((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'),
                         "Invalid known-resident GUID digits");
                need(resident.insert(lower(value)).second, "Duplicate known-resident GUID");
            }
            need(particle.HasMember("providers") && particle["providers"].IsArray() && particle["providers"].Size() > 0,
                 "Particle dependency closure is absent");
            for (const auto &provider : particle["providers"].GetArray())
                if (!resident.contains(lower(text(provider, "guid"))))
                    notes.push_back("Particle provider " + text(provider, "type") + " 0x" + text(provider, "guid") +
                                    " is not in the residency contract; effects using it show only if the game "
                                    "loads it.");
            admit(contract_path, "source/particle-residency-contract.json");
            }
        }
        else if (!o.particle_residency_contract.empty())
            notes.push_back("The particle residency contract was not used: this map has no particle effects.");
        need(mod_artifacts == admitted_mod_artifacts,
             "Candidate contains unsupported/unverified generated mod artifacts");
        result.rpaks = rpaks.size();
        result.warnings = {
            "Offline native map-mod assembly only; engine loading and provider/material completeness remain "
            "unverified.",
            "Only explicitly curated package files are included; no stock map RPAK is requested automatically.",
            "Package preload order follows supplied RPAK order. External providers, semantic dependency order and game "
            "residency are not inferred."};
        if (cube_texture_missing)
            result.warnings.push_back(
                "No captured map cubemap was supplied, so reflections use a cubemap in the map's sky ambient colour.");
        if (particles)
            result.warnings.push_back(
                "Particle provider closure is validated or explicitly caller-attested according to the supplied "
                "residency contract; in-game residency remains unverified. No source map package is requested "
                "automatically.");
        if (source_proof.active)
            result.warnings.push_back(
                "SOURCE-CONVERTED TEST PROFILE: engine_ready=false. Source lighting, gameplay, triggers, effects, "
                "navigation and native runtime behavior are not yet a faithful playable-port claim. The selected "
                "source bootstrap entities are included; unsupported source entities remain deferred.");
        if (source_proof.source_prop_lighting)
            result.warnings.push_back(
                "SOURCE STATIC-PROP LIGHTING: exact source probes and remapped per-prop lighting bindings are "
                "retained; runtime pixel parity and surface realtime lighting remain unverified.");
        if (source_proof.source_realtime_lighting)
            result.warnings.push_back(
                "SOURCE REALTIME LIGHTING: all four source light IDs, light tables and world-light records are "
                "retained; visibility uses native BC5 quantization. Directional environment and runtime visual parity "
                "remain separate.");
        if (source_proof.source_sky_lighting && !source_proof.source_realtime_lighting)
            result.warnings.push_back(
                "SOURCE SKY LIGHTING ONLY: actual source sky irradiance/direction atlas and lit UVs preserved; source "
                "direct/realtime light contributions and compiled environment-index behavior remain "
                "unverified/unconverted. This is not a full lighting port.");
        if (rpaks.empty())
            result.warnings.push_back(
                "No RPAKs supplied. Existing base-game providers may be insufficient for custom or cross-map assets.");
        result.warnings.insert(result.warnings.end(), notes.begin(), notes.end());
        if (std::filesystem::exists(target))
        {
            plain_chain(target);
            target_handle = relative_file(parent_handle.get(), target.filename(), true, true);
            auto marker = relative_file(target_handle.get(), path_utf8(MapModReceipt::file));
            auto previous = json(read(marker.get(), whole_file));
            need(text(previous, "schema") == MapModReceipt::schema && text(previous, "map") == o.map_name,
                 "Existing mod is unowned or belongs to a different map");
            for (const auto &item : std::filesystem::recursive_directory_iterator(target))
            {
                auto status = item.symlink_status();
                need(!std::filesystem::is_symlink(status) &&
                         (std::filesystem::is_directory(status) || std::filesystem::is_regular_file(status)),
                     "Owned mod contains a nonregular object");
                auto attr = GetFileAttributesW(item.path().c_str());
                need(attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_REPARSE_POINT),
                     "Owned mod contains a reparse point");
            }
        }
        for (unsigned attempt = 0; attempt < 32; ++attempt)
        {
            result.retained_staging = parent / unique_name(".resource-map-mod-stage-");
            bool collision = false;
            stage_handle = relative_file(parent_handle.get(), result.retained_staging.filename(), true, true, true,
                                         false, &collision);
            if (!collision)
                break;
            if (attempt == 31)
                throw Error("Cannot reserve packaging staging directory");
        }
        own_scratch(result.retained_staging);
        std::vector<Handle> directories, files;
        std::map<std::string, HANDLE> directories_created;
        std::ostringstream manifest;
        manifest << "[";
        bool comma = false;
        auto directory = [&](const Path &rel) {
            Path cumulative;
            for (const auto &part : rel)
            {
                cumulative /= part;
                auto key = lower(path_text(cumulative));
                if (!directories_created.contains(key))
                {
                    auto parent_key = lower(path_text(cumulative.parent_path()));
                    auto root =
                        cumulative.parent_path().empty() ? stage_handle.get() : directories_created.at(parent_key);
                    auto handle = relative_file(root, cumulative.filename(), true, false, true);
                    directories_created.emplace(key, handle.get());
                    directories.push_back(std::move(handle));
                }
            }
        };
        auto output = [&](const std::string &route) {
            auto rel = checked_relative(route);
            directory(rel.parent_path());
            auto root = rel.parent_path().empty() ? stage_handle.get()
                                                  : directories_created.at(lower(path_text(rel.parent_path())));
            return relative_file(root, rel.filename(), false, false, true, true);
        };
        auto record = [&](const std::string &route, const Digest &d) {
            if (comma)
                manifest << ',';
            comma = true;
            manifest << "{\"path\":" << json_string(route) << ",\"bytes\":" << d.bytes
                     << ",\"sha256\":" << json_string(d.sha) << '}';
            ++result.files;
        };
        auto check = [&](Handle &h, const Digest &expected) {
            need(FlushFileBuffers(h.get()) != 0, "Cannot flush staged package file");
            auto actual = digest(h.get(), o);
            need(actual.bytes == expected.bytes && actual.sha == expected.sha,
                 "Staged package bytes differ from input");
            return actual;
        };
        auto verify = [&](Handle h, const std::string &route, const Digest &expected) {
            record(route, check(h, expected));
            files.push_back(std::move(h));
        };
        // The native streaming loader opens every declared stream file with CreateFileA relative to the game
        // root; mod search paths do not apply. Every RPAK that streams from a STARPAK shipped in this mod is
        // therefore bound to that STARPAK's installed path, and nothing is published while one is unresolved.
        std::map<std::string, std::string> supplied_streams;
        {
            for (const auto &[name, index] : assets)
                if (lower(path_text(inputs[index].path.extension())) == ".starpak")
                    supplied_streams.emplace(name, std::string(RespawnModLayout::mods) + o.mod_folder + "/" +
                                                       inputs[index].route);
            for (const auto &name : rpaks)
            {
                const auto &input = inputs.at(assets.at(lower(name)));
                auto replaced = relocated_outputs.find(input.route);
                if (replaced == relocated_outputs.end())
                {
                    const auto storage = file_view(input.path);
                    if (unresolved_mod_stream_paths(storage->span(), supplied_streams).empty())
                        continue;
                    replaced = relocated_outputs
                                   .emplace(input.route, bind_mod_stream_paths(storage->span(), supplied_streams))
                                   .first;
                }
                const auto unresolved = unresolved_mod_stream_paths(replaced->second, supplied_streams);
                need(unresolved.empty(),
                     name + " streams from " + (unresolved.empty() ? std::string{} : unresolved.front()) +
                         ", which the game cannot open; the STARPAK is installed inside the mod folder");
            }
        }
        // Create routes serially. Each worker owns a separate input/output handle pair.
        std::vector<Handle> staged;
        std::vector<char> linked(inputs.size(), 0);
        // Named textures and materials (materials/**.vtf, **.vmt: the map cubemaps, cloud masks, camera pictures) are
        // delivered inside the map VPK only, as shipped S3 maps carry them (map_mod_package_vpk.inl); they get no loose
        // copy. The game never opens a loose .vmt while VPKs are mounted (KeyValues::LoadFromFile): the
        // material becomes the error checkerboard without a log line. NPC settings get no loose copy either: a
        // loose copy in a mod never wins over the game's own, and it would be read on other maps.
        const auto named_material_file = [](std::string_view route) {
            return route.starts_with("materials/") && (route.ends_with(".vtf") || route.ends_with(".vmt"));
        };
        // What the map VPK carries, or the files package of the map (map_mod_package_rpak.inl). The map and its entities
        // stay loose besides a VPK. Besides a files package they do not: without the plugin the game would find the loose
        // map, start it and fail on the files it lacks, where a map that is not there gets a clear message.
        const auto archive_member = [&](const std::string &route) {
            if (required_ai_settings.contains(route) || named_material_file(route))
                return true;
            return o.archive_map && route.substr(0, route.rfind('/')) == "maps" &&
                   (route.ends_with(".bsp") || route.ends_with(".ent"));
        };
        std::vector<char> archived_only(inputs.size(), 0);
        const auto level = map_layout_folder("pakFolder") + o.map_name + ".rpak";
        const bool own_level = routes.contains(lower(level));
        for (std::size_t i = 0; i < inputs.size(); ++i)
        {
            const auto &input = inputs[i];
            if (const auto route = lower(input.route);
                named_material_file(route) || required_ai_settings.contains(route) ||
                (files_in_rpak && archive_member(route)))
            {
                need(!relocated_outputs.contains(input.route), "Unexpected map archive member");
                archived_only[i] = 1;
                staged.emplace_back();
                continue;
            }
            if (!relocated_outputs.contains(input.route))
            {
                auto rel = checked_relative(input.route);
                directory(rel.parent_path());
                auto root = rel.parent_path().empty() ? stage_handle.get()
                                                      : directories_created.at(lower(path_text(rel.parent_path())));
                if (link_handle(input.handle.get(), root, rel.filename()))
                {
                    staged.push_back(relative_file(root, rel.filename()));
                    linked[i] = 1;
                    continue;
                }
            }
            staged.push_back(output(input.route));
        }
        std::vector<Digest> verified(inputs.size());
        map_parallel_for(inputs.size(), {}, [&](std::size_t i) {
            if (archived_only[i])
                return;
            auto &input = inputs[i];
            auto &h = staged[i];
            auto replacement = relocated_outputs.find(input.route);
            // A hard link is the admitted file object itself; its input handle has denied writers
            // since the identity was hashed, so a matching file id and size proves the bytes.
            if (linked[i] && same_file_object(h.get(), input.handle.get()) && size(h.get()) == input.identity.bytes)
                verified[i] = input.identity;
            else if (linked[i])
            {
                auto shared = digest(h.get(), o);
                need(shared.bytes == input.identity.bytes && shared.sha == input.identity.sha,
                     "Linked input differs from its identity");
                verified[i] = shared;
            }
            else if (replacement == relocated_outputs.end())
            {
                need(copy_stream(input.handle.get(), o, h.get()) == input.identity.bytes,
                     "Immutable input changed during copy");
                verified[i] = check(h, input.identity);
            }
            else
            {
                auto original = digest(input.handle.get(), o);
                need(original.bytes == input.identity.bytes && original.sha == input.identity.sha,
                     "Immutable relocation input changed");
                auto &bytes = replacement->second;
                for (std::size_t at = 0; at < bytes.size();)
                {
                    cancelled(o);
                    const auto count = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - at, 1024 * 1024));
                    DWORD written{};
                    need(WriteFile(h.get(), bytes.data() + at, count, &written, nullptr) && written == count,
                         "Relocated output write failed");
                    at += written;
                }
                Digest expected;
                expected.bytes = bytes.size();
                expected.sha = sha256_hex(bytes);
                verified[i] = check(h, expected);
            }
        });
        for (std::size_t i = 0; i < inputs.size(); ++i)
        {
            if (archived_only[i])
                continue;
            record(inputs[i].route, verified[i]);
            files.push_back(std::move(staged[i]));
        }
        auto generated = [&](const std::string &route, std::span<const std::uint8_t> b) {
            need(routes.insert(lower(route)).second, "Generated file collides with curated input");
            auto h = output(route);
            DWORD written{};
            need(b.size() <= MAXDWORD &&
                     WriteFile(h.get(), b.data(), static_cast<DWORD>(b.size()), &written, nullptr) &&
                     written == b.size(),
                 "Cannot write generated package metadata");
            Digest expected;
            expected.bytes = b.size();
            expected.sha = sha256_hex(b);
            verify(std::move(h), route, expected);
        };
        auto generated_text = [&](const std::string &route, std::string_view s) {
            generated(route, {reinterpret_cast<const std::uint8_t *>(s.data()), s.size()});
        };
        for (const auto &[key, file] : color_correction_files)
            generated(file.first, file.second);
        if (!o.match_script.empty() && !particles)
        {
            ParticlePrecachePlan plan;
            plan.map_name = o.map_name;
            plan.mod_id = mod_id;
            compose_mod_scripts(plan, o.match_script);
            for (const auto &file : plan.files)
                generated(file.path, file.bytes);
        }
#include "map_mod_package_vpk.inl"
        if (!files_in_rpak && !map_archive_written)
            for (const auto context : RespawnMapVpkNaming::contexts)
            {
                generated("vpk/" + RespawnMapVpkNaming::dir_name(context, o.map_name),
                          empty_vpk_directory());
                generated("vpk/" + RespawnMapVpkNaming::archive_name(context, o.map_name, 0), {});
            }
        if (!files_in_rpak)
            generated_text("vpk/enable.txt", "1\n");
        std::set<std::string> server_paks; // written for the dedicated server as well
        if (!places.own_table && !places.places.empty())
        {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            const auto name = o.map_name + "_places.rpak";
            const auto table = write_place_table_pak(
                o.map_name, places, (std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime);
            const auto folder = map_layout_folder("pakFolder");
            generated(folder + name, table);
            // The server script registers the table too, and a dedicated server reads only its own platform folder.
            generated(path_text((path_utf8(folder).parent_path().parent_path() / PakLists::server_platform / name)
                                    .generic_wstring()),
                      table);
            rpaks.push_back(name);
            server_paks.insert(name);
        }
        // S3 always opens the map-named level package ("Loading pak file: '<map>.rpak'"). When no authored level
        // package was supplied, publish a valid empty RPak v8 (128-byte header, no assets) so that load succeeds.
        // It is loaded by the engine itself and therefore stays out of preload.rson.
        Bytes made_level;
        if (!prop_rui.empty())
        {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            const auto pak = write_static_prop_rui_pak(
                o.map_name, prop_rui, (std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime);
            // Beside a level package the project supplies, the data is a package of its own in the map's list.
            const auto name = own_level ? o.map_name + "_props.rpak" : o.map_name + ".rpak";
            if (own_level)
            {
                generated(map_layout_folder("pakFolder") + name, pak);
                rpaks.push_back(name);
            }
            else
                made_level = pak;
        }
        else if (!own_level)
        {
            FILETIME now{};
            GetSystemTimeAsFileTime(&now);
            made_level = empty_pak((std::uint64_t(now.dwHighDateTime) << 32) | now.dwLowDateTime);
        }
#include "map_mod_package_rpak.inl"
        // A quoted VDF value cannot carry quotes, backslashes or line breaks.
        // mod.vdf values are quoted KeyValues strings: control characters, backslashes and quotes cannot appear
        // literally, so they are replaced, and every replacement or default is reported.
        auto vdf = [&result](const char *field, const std::string &value, const std::string &fallback) {
            auto text = value.empty() ? fallback : value;
            bool changed = false;
            for (auto &c : text)
                if (static_cast<unsigned char>(c) < 32 || c == '\\')
                    c = ' ', changed = true;
                else if (c == '"')
                    c = '\'', changed = true;
            if (changed)
                result.warnings.push_back(std::string("Mod ") + field + " was written as \"" + text +
                                          "\": mod.vdf cannot hold control characters, backslashes or quotes.");
            return text;
        };
        if (o.map_version.empty())
            result.warnings.push_back("No mod version was given; mod.vdf uses " + MapModPackageSettings{}.version +
                                      ".");
        std::string descriptor = "\"Mod\"\n{\n    \"author\" \"" + vdf("author", o.mod_author, "ReSource") +
                                 "\"\n    \"name\" \"" + vdf("name", o.mod_name, o.map_name) + "\"\n    \"id\" \"" + mod_id +
                                 "\"\n    \"version\" \"" +
                                 vdf("version", o.map_version, MapModPackageSettings{}.version) +
                                 "\"\n    \"description\" \"" +
                                 vdf("description", o.mod_description, "Apex map made with ReSource") + "\"\n}\n";
        generated_text("mod.vdf", descriptor);
        if (!every_map_paks.empty())
            generated_text(map_layout_folder("pakFolder") + PakLists::preload_file, preload_list(every_map_paks));
        std::vector<LevelPak> map_paks;
        for (const auto &name : rpaks)
            if (lower(name) != lower(o.map_name + ".rpak") &&
                std::ranges::find(every_map_paks, name) == every_map_paks.end())
                map_paks.push_back({name, server_paks.contains(name) ? PakContext::both : PakContext::client});
        // The place only the mod's own look-up finds; map_pak_lists.hpp has the reason.
        if (!map_paks.empty())
            generated_text(own_level_list(o.mod_folder, o.map_name), level_list_with({}, map_paks));
        manifest << ']';
        std::string every_map_names;
        for (const auto &name : every_map_paks)
            every_map_names += (every_map_names.empty() ? "" : ",") + json_string(name);
        // What the map needs from other mods, as the build found it.
        std::string outside = "[]";
        {
            const auto built = read_file(candidate / L"receipt.json");
            J told;
            told.Parse(reinterpret_cast<const char *>(built.data()), built.size());
            if (!told.HasParseError() && told.IsObject())
                if (const auto at = told.FindMember("outside_assets"); at != told.MemberEnd())
                {
                    rapidjson::StringBuffer buffer;
                    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
                    at->value.Accept(writer);
                    outside.assign(buffer.GetString(), buffer.GetSize());
                }
        }
        std::ostringstream receipt_out;
        receipt_out << "{\"schema\":" << json_string(MapModReceipt::schema) << ",\"map\":" << json_string(o.map_name)
                    << ",\"map_version\":" << json_string(o.map_version)
                    << ",\"engine_ready\":false"
                    << (files_in_rpak ? ",\"requires_plugins\":" + map_mod_plugin_requirement_json() : std::string())
                    << ",\"outside_assets\":" << outside
                    << ",\"files\":" << manifest.str() << ",\"" << MapModReceipt::every_map_paks << "\":["
                    << every_map_names << ']'
                    << ",\"marker_self_hashed\":false,\"warnings\":[";
        for (std::size_t i = 0; i < result.warnings.size(); ++i)
        {
            if (i)
                receipt_out << ',';
            receipt_out << json_string(result.warnings[i]);
        }
        receipt_out << "]}\n";
        result.receipt_json = receipt_out.str();
        generated_text(MapModReceipt::file, result.receipt_json);
        // Windows refuses directory publication while writable descendant handles
        // remain open. Every file has been flushed and SHA-verified; close only the
        // staged descendants, retaining the stage object and selected-parent pins.
        files.clear();
        directories.clear();
        cancelled(o);
        if (target_handle.get() != INVALID_HANDLE_VALUE)
        {
            result.backup_directory = next_map_mod_backup(result.output_directory.parent_path());
            const auto backups = result.backup_directory.parent_path();
            std::filesystem::create_directories(backups);
            plain_chain(backups);
            backup_handle = open_file(backups, true);
            move_handle_into(target_handle.get(), backup_handle.get(), result.backup_directory.filename());
            moved_old = true;
        }
        rename_handle(stage_handle.get(), parent_handle.get(), target);
        result.retained_staging.clear();
        result.published = true;
        // A rebuild overwrites: the previous owned mod is only held until the new one is in place.
        if (moved_old)
        {
            moved_old = false;
            target_handle = Handle{};
            std::error_code removal;
            std::filesystem::remove_all(result.backup_directory, removal);
            if (removal)
                result.warnings.push_back("Previous mod could not be removed from " +
                                          path_text(result.backup_directory) + ": " + removal.message());
            else
            {
                backup_handle = Handle{};
                std::filesystem::remove(result.backup_directory.parent_path(), removal); // only when empty
                result.backup_directory.clear();
            }
        }
        backup_handle = Handle{};
        remove_superseded_backups(result.output_directory.parent_path(), o.map_name, result.warnings);
        out = std::move(result);
        return true;
    }
    catch (const std::exception &e)
    {
        error = e.what();
        if (moved_old)
        {
            try
            {
                move_handle_into(target_handle.get(), parent_handle.get(), result.output_directory.filename());
                result.backup_directory.clear();
            }
            catch (const std::exception &restore)
            {
                error += "; previous owned mod remains safely retained at " + path_text(result.backup_directory) +
                         ": " + restore.what();
            }
        }
        out = std::move(result);
        return false;
    }
}
int run_map_mod_package(std::span<const std::string> args)
{
    try
    {
        MapModPackageOptions o;
        std::set<std::string> once;
        for (std::size_t i = 0; i < args.size(); ++i)
        {
            auto key = args[i];
            need(i + 1 < args.size(), "Map mod CLI option requires a value");
            auto value = args[++i];
            if (key == "--asset")
                o.curated_assets.push_back(path_utf8(value));
            else if (key == "--every-map-asset")
                o.every_map_assets.push_back(path_utf8(value));
            else
            {
                need(once.insert(key).second, "Repeated map mod CLI option");
                if (key == "--vpk")
                {
                    need(value == "0" || value == "1", "Expected --vpk 0 or 1");
                    o.archive_map = value == "1";
                }
                else if (key == "--game-folder")
                    o.game_folder = path_utf8(value);
                else if (key == "--files")
                {
                    need(value == "vpk" || value == "rpak", "Expected --files vpk or rpak");
                    o.file_store = value == "rpak" ? MapFileStore::rpak : MapFileStore::vpk;
                }
                else if (key == "--candidate")
                    o.candidate_directory = path_utf8(value);
                else if (key == "--parent")
                    o.destination_parent = path_utf8(value);
                else if (key == "--match-script")
                    o.match_script = read_map_match_script(path_utf8(value));
                else if (key == "--source-analysis")
                    o.source_analysis_profile = path_utf8(value);
                else if (key == "--particle-contract")
                    o.particle_residency_contract = path_utf8(value);
                else if (key == "--folder")
                    o.mod_folder = value;
                else if (key == "--map")
                    o.map_name = value;
                else if (key == "--version")
                    o.map_version = value;
                else
                    throw Error("Unknown map mod CLI option");
            }
        }
        need(!o.candidate_directory.empty() && !o.destination_parent.empty(),
             "Map mod CLI requires --candidate and --parent");
        MapModPackageResult result;
        std::string error;
        need(package_map_mod(o, result, error), error);
        std::cout << "{\"published\":true,\"engine_ready\":false,\"output\":"
                  << json_string(path_text(result.output_directory))
                  << ",\"backup\":" << json_string(path_text(result.backup_directory)) << ",\"files\":" << result.files
                  << "}\n";
        return 0;
    }
    catch (const std::exception &e)
    {
        std::cerr << "Map mod package: " << e.what() << '\n';
        return 2;
    }
}
}
