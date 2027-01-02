#pragma once
#include "foundation/core.hpp"
#include <functional>
#include <array>

namespace rsr
{
// A patch whose files are there but are not those it was made for. Its contents cannot be rebuilt; its own asset table
// can still be read (open_patch_table).
struct ChainMismatch : Error
{
    using Error::Error;
};
struct ChainInputIdentity
{
    fs::path path;
    std::uint64_t stored_bytes = 0, expanded_bytes = 0;
    std::string sha256, encoding;
    std::array<std::uint8_t, 128> source_header{};
};
struct ChainStreamReference
{
    std::string reference;
    fs::path path;
    std::size_t handle = 0;
    bool optional = false;
};
// Bytes of the pages, counted from page 0, that lie in a file of the chain as they are. What no range names was
// written into the patch file itself.
struct ChainRange
{
    std::uint64_t place = 0, count = 0, offset = 0; // offset: in the unpacked file
    std::size_t file = 0;                           // in RpakChain::inputs
};
struct RpakChain
{
    Bytes image; // owned normalized standalone image, never runtime-relocated
    StoragePtr listed; // the same instead of image for who only lists packages: made where it is read
    fs::path selected_path;
    std::string family;
    std::vector<ChainInputIdentity> inputs; // selected top first, then its declared dependency order
    std::vector<std::string> mandatory_streams, optional_streams;
    std::vector<ChainStreamReference> streams; // preserves handles and duplicate references
    std::string normalized_sha256;
    std::vector<ChainRange> ranges; // by place
    std::size_t operations = 0, source_consumed = 0, replacement_consumed = 0;
};
// Shared only by the readers of 1 scan. Each file is read, hashed and unpacked once; one that is replaced, with
// another size or time, is read again.
class ChainDecodeCache
{
    struct Impl;
    std::shared_ptr<Impl> impl;

  public:
    explicit ChainDecodeCache(std::uint64_t budget);
    // For a scan that knows its packages: the files of a patch family are given back once all of its packages were
    // finished(). reading_order() is the order, as indexes, that keeps each family together.
    ChainDecodeCache(std::uint64_t budget, std::span<const fs::path> packages);
    const std::vector<std::size_t> &reading_order() const;
    void finished(const fs::path &package);
    std::uint64_t held_bytes() const;
    void hold_at_least(std::uint64_t bytes); // raises the budget, for files whose memory the caller has reserved
    Impl &state();
};
// The unpacked file of a package whose patches are read in the same scan, from the files that they share: it is read and
// unpacked once for its own table and for theirs. Null outside such a scan, for a package without others of its family,
// and for a file that is no part of a chain.
std::shared_ptr<const Bytes> shared_package_file(const fs::path &package);
// Stored bytes of the RPAK files that were read whole since the program started.
std::uint64_t package_bytes_read();
void count_package_read(std::uint64_t stored_bytes);
// Packages that this thread opens while it lives are only listed (names, types, GUIDs, versions): what needs no name is
// left out, that is whether each asset can be exported and the digests of the files.
class PackageListScope
{
    bool previous;

  public:
    explicit PackageListScope(bool only = true);
    ~PackageListScope();
    PackageListScope(const PackageListScope &) = delete;
    PackageListScope &operator=(const PackageListScope &) = delete;
    static bool active();
};
// Of the packages that this thread opens while it lives only these assets are exported. Whether they can be is found out
// for them alone; the others are listed like inside a PackageListScope, with their names.
class PackageWantScope
{
  public:
    using Wanted = std::function<bool(const Asset &)>;
    explicit PackageWantScope(const Wanted *wanted); // null: all of them
    ~PackageWantScope();
    PackageWantScope(const PackageWantScope &) = delete;
    PackageWantScope &operator=(const PackageWantScope &) = delete;
    static const Wanted *active();

  private:
    const Wanted *previous;
};
// How many assets were looked into for whether they can be exported since the program started.
std::uint64_t inspected_for_export();
struct ChainDecodeScope
{
    explicit ChainDecodeScope(ChainDecodeCache &);
    ~ChainDecodeScope();
    ChainDecodeCache *previous;
};
// A package and its numbered patches are 1 family: name.rpak, name(01).rpak, ... patch: the number, 0 without one.
std::wstring package_family(const fs::path &path, unsigned long *patch = nullptr);
// The same without the folder: enough among the files of 1 folder, and no question to the system.
std::wstring package_family_name(const fs::path &file, unsigned long *patch = nullptr);
// package_family of each. A folder is resolved once for all its files.
std::vector<std::wstring> package_families(std::span<const fs::path> packages);
// A file the package names: beside it, or where the game looks when a mod does not bring it, in the same folder of the
// game that holds the mod.
fs::path beside_package(const fs::path &package, const fs::path &name);
// The STARPAK that a package names. A name without a folder means the package folder of the game.
fs::path stream_file(const fs::path &package, const std::string &name);
// The newest patch of each family, in the order given. It holds the whole package as the game loads it; the older ones
// are the same package again, before its later patches.
std::vector<fs::path> newest_patches(std::span<const fs::path> packages);
// What opening a package holds in memory at most, worked out from the headers of the files it is made of. The size on
// disk says little: a patch of a few KB unpacks its whole family.
std::uint64_t package_memory_cost(const fs::path &path);
// All files of a patch family unpacked. Its packages are made from them together, so whoever reads several counts them once.
std::uint64_t package_family_memory(const fs::path &path);
// The complete asset table lives in the top patch, before the page commands.
std::vector<std::uint64_t> patch_asset_guids(const fs::path &path, const Bytes &top);
// The package of a patch from its own file alone: type, version, GUID and dependencies of each asset, no contents.
// cause: why there is no more.
Package open_patch_table(const fs::path &path, const std::string &cause);
inline constexpr std::string_view patch_table_only = "patch-table"; // Package::storage_encoding of such a package
// Accepts native v7/v8 patch sources; produces a normalized v8 logical image.
// digests: false for who only reads the package; the digests of the result can then be empty. Inside a PackageListScope
// such a reader gets RpakChain::listed instead of the image, so take it with chain_storage.
RpakChain reconstruct_rpak_chain(const fs::path &top_path, Bytes top_bytes = {}, bool digests = true);
StoragePtr chain_storage(RpakChain &chain);
// The same for any package: a chain by its numbered file, or 1 package without patches.
RpakChain open_rpak_family(const fs::path &path);
// The next file of the chain: image, a changed normalized image of base, as name(NN).rpak. It holds only what is new,
// written for the version of base, and needs the files it names beside it, unchanged.
struct NextPatch
{
    Bytes file;
    std::string name;
    unsigned long number = 0;
    std::uint64_t written = 0;    // bytes of page data in it
    std::vector<fs::path> needs;  // the files of the chain it reads
};
NextPatch next_rpak_patch(const RpakChain &base, std::span<const std::uint8_t> image);
// unsaved: the selected file is not on the drive yet.
void verify_rpak_chain_sources(const RpakChain &chain, bool unsaved = false);
// Serialize the normalized image in its original engine container version.
Bytes serialize_flattened_rpak_chain(const RpakChain &chain);
// Into the new folder <family><word><number> of output_directory.
fs::path save_flattened_rpak_chain(const RpakChain &chain, const fs::path &output_directory,
                                   std::string_view word = "_flattened_");
void test_rpak_chain();
}
