#pragma once
#include "foundation/core.hpp"
#include <array>

namespace rsr
{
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
struct RpakChain
{
    Bytes image; // owned normalized standalone image, never runtime-relocated
    fs::path selected_path;
    std::string family;
    std::vector<ChainInputIdentity> inputs; // selected top first, then its declared dependency order
    std::vector<std::string> mandatory_streams, optional_streams;
    std::vector<ChainStreamReference> streams; // preserves handles and duplicate references
    std::string normalized_sha256;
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
    Impl &state();
};
struct ChainDecodeScope
{
    explicit ChainDecodeScope(ChainDecodeCache &);
    ~ChainDecodeScope();
    ChainDecodeCache *previous;
};
// A package and its numbered patches are 1 family: name.rpak, name(01).rpak, ... patch: the number, 0 without one.
std::wstring package_family(const fs::path &path, unsigned long *patch = nullptr);
// The newest patch of each family, in the order given. It holds the whole package as the game loads it; the older ones
// are the same package again, before its later patches.
std::vector<fs::path> newest_patches(std::span<const fs::path> packages);
// What opening a package holds in memory at most, worked out from the headers of the files it is made of. The size on
// disk says little: a patch of a few KB unpacks its whole family.
std::uint64_t package_memory_cost(const fs::path &path);
// The complete asset table lives in the top patch, before the page commands.
std::vector<std::uint64_t> patch_asset_guids(const fs::path &path, const Bytes &top);
// Accepts native v7/v8 patch sources; produces a normalized v8 logical image.
RpakChain reconstruct_rpak_chain(const fs::path &top_path, Bytes top_bytes = {});
void verify_rpak_chain_sources(const RpakChain &chain);
// Serialize the normalized image in its original engine container version.
Bytes serialize_flattened_rpak_chain(const RpakChain &chain);
fs::path save_flattened_rpak_chain(const RpakChain &chain, const fs::path &output_directory);
void test_rpak_chain();
}
