#pragma once
// Kept lighting bakes.
// A bake is a function of what it reads: the compiled scene, the map data written before it, its options and the cube
// samples file they name, the data profiles, the build of the tool and the processor that does the arithmetic. The
// lumps a bake changes are kept in a file under a key of all of that, and a later build with the same key takes them
// back instead of baking again.
// The key leaves out what no bake reads and what does not change what a bake makes: the entity text lumps, the preview
// light, messages and timings, the number of workers and the memory budget. A build that
// changed nothing but entity text therefore keeps its lighting.
// 1 file per bake of a build, replaced when its inputs change, so a map keeps its last bakes and nothing more.
//
// Whoever makes a bake read something new has to put it into the key in map_baked_cache.cpp. Members added to the
// structs the key is made of stop that file from compiling until they are sorted there; a new read of something
// that is left out today, of a setting or of a file does not, and has to be added by hand.
#include "formats/map_baked_lighting.hpp"
#include "formats/map_bsp_job.hpp"
#include "formats/map_scripts.hpp"
#include "formats/asset_locator.hpp"
#include "foundation/core.hpp"
#include <atomic>
#include <span>
#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::map::baked_cache
{
using Digest = std::array<unsigned char, 32>;
// 1 named input of a bake and the digest of its content.
using Input = std::pair<std::string, Digest>;

// Where the bakes of the map with this name are kept: its folder in the cache of the workspace, for
// BakedLightingOptions::cache. Empty, which keeps nothing, when the name is not a map name.
std::filesystem::path folder_of(std::string_view map_name);

// The bakes of 1 callback: the bake that makes the surface light of the map and the bakes that are given that light.
struct Session;
std::shared_ptr<Session> open(const std::filesystem::path &folder);

// What 1 bake is kept under.
struct Ticket
{
    std::filesystem::path file; // empty: this bake is neither taken back nor kept, and `unusable` says why
    Digest key{};
    std::vector<Input> inputs; // what the key is made of, so a later build can say which of them changed
    bool own_light{};          // the bake makes the surface light itself: its file holds that light too
    ParallelStats parallel;    // the hashing
    std::string unusable;
};
// What a bake left, without the lumps it did not change.
struct Kept
{
    std::vector<std::pair<std::size_t, bsp::Lump>> lumps; // every lump the bake changed, by lump id
    std::vector<std::uint8_t> surface_light;               // SurfaceLight::kept() of a bake that made its own
    std::size_t samples{}, shadow_rays{}, shadowed_rays{}, pages{};
    std::vector<std::string> warnings, alerts;
};
// Hashes everything the bake of `image` reads, on all the workers the options allow. Does not throw.
Ticket admit(Session &session, const CompileResult &scene, const bsp::Container &image,
             const bsp::GeometryInfo &geometry, const BakedLightingOptions &options);
// True with the kept bake of this ticket, every byte of it checked. False when there is none: `why` is empty when
// nothing was kept yet, and else a sentence for the build notes that says what changed or what is wrong with the file.
bool load(const Ticket &ticket, const BakedLightingOptions &options, Kept &kept, ParallelStats &parallel,
          std::string &why);
// Keeps a finished bake in place of the one kept before: `after` is what the bake made of `before`. False with the
// reason when it could not be kept; the file kept before is then still whole.
bool store(const Ticket &ticket, const BakedLightingOptions &options, const bsp::Container &before,
           const bsp::Container &after, const BakedLightingInfo &info, std::string &why);
// Tells the session which light the bake of this ticket made or took back, so the bakes given it are kept too.
void remember(Session &session, const Ticket &ticket, const std::shared_ptr<const SurfaceLight> &light);

// The light probes, which are baked behind everything else of the map and read all of it: the scene with the probe
// positions and the lit models, the static props, the light of the surfaces and the image. `image` is the one the
// probes go into, before they do; ids: the lumps they are.
Ticket admit_probes(Session &session, const CompileResult &scene, const bsp::StaticPropDictionary &props,
                    const bsp::Container &image, const BakedLightingOptions &options, std::size_t samples);
bool load_probes(const Ticket &ticket, std::span<const unsigned> ids, bsp::Container &image, std::size_t &count,
                 std::vector<std::string> &notes, std::string &why);
bool store_probes(const Ticket &ticket, std::span<const unsigned> ids, const bsp::Container &image, std::size_t count,
                  const std::vector<std::string> &notes, std::string &why);

// The packed assets of a map: the packages with its models, materials and textures, and what the compile takes from
// them. They follow from the names the map uses, its scripts, the packages they are read from (told by path, size and
// time, like everywhere in the tool), the files of the installed game, the data profiles and the build of the tool. A
// build that moved objects or changed shapes and lights keeps them. 1 file per map, in the folder of its bakes.
// asked: what the caller put into the output before the packing.
Ticket admit_assets(const std::filesystem::path &folder, const Document &document, std::string_view map_name,
                    std::span<const Package> packages, const bsp::CandidateAssetIsolationOutput &asked,
                    const std::atomic_bool *cancel);
// True with the kept assets of this ticket in `kept`, every byte checked. False otherwise: `why` as for load().
bool load_assets(const Ticket &ticket, const Document &document, bsp::CandidateAssetIsolationOutput &kept,
                 const std::atomic_bool *cancel, std::string &why);
// Keeps what the packing made of `document`. `made` is only read.
bool store_assets(const Ticket &ticket, const Document &document, bsp::CandidateAssetIsolationOutput &made,
                  std::string &why);

// The signals and flags in the animations a map can play, and everything that was looked up to find them: the names the
// map uses, the assets those refer to that are not in the same package, and the packages that were opened. They are
// taken back while the index of the installed assets gives the same answers and the packages are the same files.
struct KeptEvents
{
    std::set<map_scripts::EventName> events;
    std::vector<std::uint64_t> looked_up;
    std::vector<std::filesystem::path> opened;
};
// Without a word on failure: reading the animations again is all that follows.
bool load_events(const std::filesystem::path &folder, const std::set<std::string> &names, const AssetLocator &index,
                 std::set<map_scripts::EventName> &events);
void store_events(const std::filesystem::path &folder, const std::set<std::string> &names,
                  const AssetLocator &index, const KeptEvents &made);
}
