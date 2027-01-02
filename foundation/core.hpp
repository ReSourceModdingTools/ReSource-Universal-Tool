#pragma once
#include <mutex>
#include <algorithm>
#include <atomic>
#include <functional>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <source_location>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace rsr
{
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
struct Error : std::runtime_error
{
    using std::runtime_error::runtime_error;
};
struct View
{
    std::span<const std::uint8_t> bytes;
    std::size_t size() const { return bytes.size(); }
    // The bounds check and the field reads are defined here so that every parser inlines them, in every build
    // configuration; only the failure is out of line. (Little-endian host, asserted in formats/core.cpp: fixed-width
    // fields load with one unaligned copy.)
    void require(std::uint64_t offset, std::uint64_t count) const
    {
        if (offset > size() || count > size() - offset)
            out_of_range(offset);
    }
    View slice(std::uint64_t offset, std::uint64_t count) const
    {
        require(offset, count);
        return View{bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(count))};
    }
    std::uint8_t u8(std::uint64_t at) const
    {
        require(at, 1);
        return bytes[at];
    }
    std::uint16_t u16(std::uint64_t at) const
    {
        require(at, 2);
        return static_cast<std::uint16_t>(bytes[at] | (std::uint16_t(bytes[at + 1]) << 8));
    }
    std::uint32_t u32(std::uint64_t at) const
    {
        require(at, 4);
        std::uint32_t value;
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        return value;
    }
    std::uint64_t u64(std::uint64_t at) const
    {
        require(at, 8);
        std::uint64_t value;
        std::memcpy(&value, bytes.data() + at, sizeof(value));
        return value;
    }
    // Throws the Error of a region that does not fit the view.
    [[noreturn]] static void out_of_range(std::uint64_t at);
    // NUL-terminated string; the scan is bounded by the view (and maximum when a field declares one).
    std::string cstring(std::uint64_t at, std::size_t maximum = SIZE_MAX) const;
};
// Who keeps account of files that are read, written and hashed (foundation/job_log.cpp); empty: nobody.
enum class FileUse
{
    read,
    write,
    hash
};
using FileWatch = void (*)(FileUse use, const fs::path &path, std::uint64_t size, std::uint64_t bytes, double seconds,
                           std::string_view digest, const std::source_location &where);
inline std::atomic<FileWatch> file_watch{nullptr};
Bytes read_file(const fs::path &path, const std::source_location &where = std::source_location::current());
Bytes read_range(const fs::path &path, std::uint64_t offset, std::uint64_t size,
                 const std::source_location &where = std::source_location::current());
std::string hex64(std::uint64_t value);
std::string json_string(std::string_view value);
std::string lower(std::string value);
// Shared material identity: lowercase, '/' separators, without the "material/" (RPAK)
// or "materials/" (Source) root and without a material container extension
// (.vmt, .rson, .rpak). Every material lookup compares names in this form.
std::string material_asset_key(std::string_view name);
// Physical memory currently available to this process (GlobalMemoryStatusEx ullAvailPhys).
std::uint64_t available_physical_memory();
std::string crc32_hex(std::span<const std::uint8_t> bytes);
std::string sha256_hex(std::span<const std::uint8_t> bytes,
                       const std::source_location &where = std::source_location::current());
using Sha256Sink = std::function<void(std::span<const std::uint8_t>)>;
std::string sha256_stream(const std::function<void(const Sha256Sink &)> &produce,
                          const std::source_location &where = std::source_location::current());
fs::path checked_relative(std::string_view name);
// A STARPAK a package declares (game-root-relative, e.g. paks/Win64/pc_all.starpak): the file of that name beside the
// package, else the declared path under the nearest ancestor folder holding it (mod packages stream from the game's
// paks). Returns the beside-the-package path when no candidate exists, so callers report that path.
// A folder with paks/Win64 and a program: an installed game.
bool game_root(const fs::path &folder);
fs::path streaming_companion(const fs::path &package, std::string_view declared);
fs::path path_utf8(std::string_view name);
std::string path_text(const fs::path &path, bool generic = true);
// A folder that is not there yet: `folder` itself, else the same name with the next free number (_2, _3 and so on).
std::string free_folder(const fs::path &folder);
struct Range
{
    std::uint64_t offset = 0, size = 0;
};
struct Chunk
{
    std::uint16_t archive = 0;
    std::uint64_t offset = 0, stored = 0, expanded = 0;
};
struct Asset
{
    std::size_t index = 0;
    std::uint64_t guid = 0;
    std::string name, type;
    std::uint32_t version = 0;
    // A named part of the asset at index, listed after all assets of the package with the same GUID: an effect of a
    // particle file that holds several. 1 + its number in the asset; 0 is a whole asset.
    std::uint32_t part = 0;
    Range header, data, preload;
    std::vector<Chunk> chunks;
    std::vector<std::uint64_t> dependencies;
    std::vector<std::string> dependency_names;
    bool native_export = false;
    std::string blocker;
    std::uint32_t crc = 0;
    std::uint64_t streaming_offset = UINT64_MAX, optional_streaming_offset = UINT64_MAX;
    // Recheck eligibility when a package supplying a required layout is unloaded.
    bool contextual_native_export = false;
};
// Immutable package byte image. Read-only contiguous range over bytes kept alive by an opaque
// owner (a heap Bytes buffer or a read-only file mapping). There is no mutable access: code that
// needs to edit or grow an image copies it into its own Bytes (to_bytes()).
class ByteStorage;
using StoragePtr = std::shared_ptr<const ByteStorage>;
class ByteStorage
{
  public:
    ByteStorage() = default;
    // A copy shares the bytes; it hashes them itself, as a fixture may edit them.
    ByteStorage(const ByteStorage &o)
        : heap_(o.heap_), data_(o.data_), size_(o.size_), owner_(o.owner_), fixture_(o.fixture())
    {
    }
    ByteStorage &operator=(const ByteStorage &) = delete;
    // Foreign memory (e.g. a mapped view) kept alive by owner.
    ByteStorage(const std::uint8_t *data, std::size_t size, std::shared_ptr<const void> owner)
        : data_(size ? data : nullptr), size_(size), owner_(std::move(owner))
    {
    }
    // Owned heap buffer.
    explicit ByteStorage(std::shared_ptr<const Bytes> heap) : heap_(heap.get()), owner_(std::move(heap)) {}
    const std::uint8_t *data() const { return heap_ ? heap_->data() : data_; }
    std::size_t size() const { return heap_ ? heap_->size() : size_; }
    bool empty() const { return size() == 0; }
    const std::uint8_t *begin() const { return data(); }
    const std::uint8_t *end() const { return data() + size(); }
    std::uint8_t operator[](std::size_t i) const { return data()[i]; }
    std::uint8_t at(std::size_t i) const
    {
        if (i >= size())
            throw std::out_of_range("ByteStorage::at");
        return data()[i];
    }
    std::span<const std::uint8_t> span() const { return {data(), size()}; }
    Bytes to_bytes() const { return Bytes(begin(), end()); }
    // SHA256 of the contents, computed once: storage is immutable. Fixture storage is not, so it is hashed every time.
    std::string sha256() const;
    // Whether a test fixture may edit these bytes in place (fixture_bytes). Nothing derived from such bytes may be
    // kept beyond the call that derived it. Read without the hash lock: a hash in progress must not hold this up.
    bool fixture() const { return fixture_.load(std::memory_order_acquire); }
    friend bool operator==(const ByteStorage &a, const Bytes &b)
    {
        return std::equal(a.begin(), a.end(), b.begin(), b.end());
    }

  private:
    friend Bytes &fixture_bytes(StoragePtr &storage);
    const Bytes *heap_ = nullptr;
    const std::uint8_t *data_ = nullptr;
    std::size_t size_ = 0;
    std::shared_ptr<const void> owner_;
    mutable std::mutex hash_mutex_;
    mutable std::string hash_;
    mutable std::atomic_bool fixture_{false};
};
// Takes ownership of a heap buffer (no copy).
StoragePtr make_storage(Bytes bytes);
// TEST FIXTURES ONLY: production code must never call this (package storage is immutable and may
// be a read-only file mapping). Returns the heap buffer of a heap-backed storage for in-place fixture
// edits (shared by every Package copy holding it, as fixtures expect). Heap buffers are allocated
// non-const by make_storage, so the cast is well-defined. Mapped/foreign storage is first replaced by
// a private heap copy.
inline Bytes &fixture_bytes(StoragePtr &storage)
{
    if (!storage || !storage->heap_)
        storage = make_storage(storage ? storage->to_bytes() : Bytes{});
    {
        std::lock_guard lock(storage->hash_mutex_);
        storage->fixture_ = true;
        storage->hash_.clear();
    }
    return const_cast<Bytes &>(*storage->heap_);
}
template <class... A> StoragePtr fixture_storage(A &&...args)
{
    return make_storage(Bytes(std::forward<A>(args)...));
}
// Read-only mapping of a whole file; nullptr when mapping is unavailable or disabled
// (RESOURCE_RPAK_MMAP=0). The view is file-backed (no private commit) and unmapped with the last owner.
StoragePtr map_file_storage(const fs::path &path);
// Sequential verification uses the shared read-only mapping and chunked SHA-256.
// Keep the storage alive while any span into it is in use.
inline StoragePtr file_view(const fs::path &path)
{
    if (auto mapped = map_file_storage(path))
        return mapped;
    return make_storage(read_file(path));
}
struct Segment
{
    std::uint64_t file_offset = 0, size = 0;
};
struct Package
{
    fs::path path;
    std::string format;
    std::uint32_t version = 0;
    StoragePtr storage;
    std::vector<Asset> assets;
    std::vector<Segment> segments;
    std::vector<std::string> warnings;
    std::vector<std::string> streaming_paths, optional_streaming_paths;
    std::uint64_t embedded_offset = 0;
    std::string storage_encoding = "raw";
    Bytes source_header;
    // A package written without the shaders its materials use (derive_map_asset_package): by shader GUID, the storage
    // of the package whose copy those materials were made for (see dependency_provider in formats/material.hpp).
    std::vector<std::pair<std::uint64_t, std::weak_ptr<const ByteStorage>>> dependency_origins;
    View view() const { return View{storage->span()}; }
};
// Package::format identifiers written by the container parsers (rpak.cpp, vpk.cpp).
namespace package_format
{
inline constexpr std::string_view rpak = "rpak", vpk = "vpk", valve_vpk = "Valve VPK", respawn_vpk = "Respawn VPK";
}
// Largest VPK member the native exporter can materialise (available physical memory).
std::uint64_t vpk_maximum_member_bytes();
inline bool is_vpk_package(const Package &p)
{
    return p.format == package_format::vpk || p.format == package_format::valve_vpk ||
           p.format == package_format::respawn_vpk;
}
struct OutputFile
{
    std::string path;
    Bytes bytes;
};
struct ExportResult
{
    std::vector<OutputFile> files;
    std::vector<std::string> warnings;
};
Package open_rpak(const fs::path &path);
// Same result as open_rpak, but uncompressed unpatched v8 packages are backed by a read-only file
// mapping (storage_encoding "mapped") instead of a heap copy; everything else falls back to open_rpak.
Package open_rpak_mapped(const fs::path &path);
Package open_vpk(const fs::path &path);
ExportResult export_rpak(const Package &package, const Asset &asset, bool raw);
ExportResult export_vpk(const Package &package, const Asset &asset, bool raw);
// The files a .vmt names: textures (materials/<name>.vtf) and included materials. Throws when it is not a VMT.
std::vector<std::string> vmt_dependencies(const Bytes &vmt);
ExportResult export_vtf_dds(std::span<const std::uint8_t> bytes, std::string_view output_name);
std::string material_report(const Package &package);
std::string material_name(const Package &package, const Asset &asset);
ExportResult export_material(const Package &package, const Asset &asset);
Bytes read_asset_stream(const Package &, const Asset &, std::uint64_t bytes, bool optional = false);
// The same stream, with the same checks, written into memory the caller owns: `out` is filled whole or the call throws.
void read_asset_stream_into(const Package &, const Asset &, std::span<std::uint8_t> out, bool optional = false);
ExportResult export_rpak_texture(const Package &package, const Asset &asset);
std::string rpak_texture_blocker(const Package &package, const Asset &asset);
ExportResult export_shader(const Package &package, const Asset &asset);
std::string shader_blocker(const Package &package, const Asset &asset);
std::string shader_preview_json(const Package &package, const Asset &asset);
ExportResult export_model(const Package &package, const Asset &asset);
std::string model_blocker(const Package &package, const Asset &asset);
ExportResult export_studio_model(const Package &package, const Asset &asset);
std::string studio_model_blocker(const Package &package, const Asset &asset);
ExportResult export_sequence(const Package &package, const Asset &asset);
std::string sequence_blocker(const Package &package, const Asset &asset);
void test_rpak();
void test_vpk();
void test_texture();
void test_material();
void test_rpak_texture();
void test_shader();
void test_model();
void test_studio_model();
void test_sequence();
int run_cli(const std::vector<std::string> &arguments);
int run_gui();
int run_gui(std::string_view explicit_settings_path);
int run_gui(std::string_view explicit_settings_path, const std::vector<fs::path> &startup_paths);
}
