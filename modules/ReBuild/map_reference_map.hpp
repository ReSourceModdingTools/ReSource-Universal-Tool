#pragma once
// Reference (default) map authoring: 1 of every authorable item plus a labelled surface playground.
// Surface kinds, layout spacing and the default sky name come from foundation/profiles/rebuild/reference-map.json;
// materials, models and audio are resolved from installed game data by property/capability.
// Every item is reported by name; nothing unresolved is skipped silently.
#include <formats/map_document.hpp>

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rsr::map
{
struct ReferenceMapItem
{
    std::string name;   // item name ("water volume", "surface: mud", ...)
    bool ok = false;    // authored into the document
    std::string reason; // what was used when ok, why not when !ok
};

struct ReferenceMapReport
{
    std::vector<ReferenceMapItem> items;
    // Surface materials the scan resolved: material, its package and the surfaceProp the scan read for it.
    struct ResolvedSurface
    {
        std::string kind, material, surface_prop;
        std::filesystem::path package;
        bool opaque = false;   // material data: no blending, no depth bias, no discard in the colour or prepass shader
        bool fluid = false;    // placed as a water volume (blended by design)
        bool own_type = false; // the material carries the surface type itself, not a related type
        std::string map; // profile surface map: the package must be that map's own (empty: any)
    };
    std::vector<ResolvedSurface> surfaces;
    // Sections of the map in profile order, with the ground each one covers.
    struct Section
    {
        std::string id, title;
        Vec3 minimum, maximum;
    };
    std::vector<Section> sections;
    // Every entity, brush and terrain the run created: its section (empty: the ground between sections) and item.
    struct Object
    {
        ObjectId id{};
        std::string section, item;
    };
    std::vector<Object> objects;
    // What an exhibit's own script makes while the map runs, which the document holds no object for.
    struct Shown
    {
        std::string item;
        Vec3 low, high;
    };
    std::vector<Shown> shown;
    // Size of every model of the map, in model space, by lower case name. A model that could not be read is absent.
    struct ModelSize
    {
        Vec3 low, high;
    };
    std::map<std::string, ModelSize> models;
    // The in-game label of each item with ground of its own: the entity, that ground, and `readable`, the distance the
    // label is read from.
    struct Sign
    {
        ObjectId id{};
        std::string item;
        Vec3 ground_low, ground_high;
        double width{}, readable{};
        bool alone{}; // the label is all the item shows
    };
    std::vector<Sign> signs;
    std::filesystem::path profile; // profile file that drove the run
    [[nodiscard]] std::size_t failed() const noexcept
    {
        std::size_t n = 0;
        for (const auto &i : items)
            n += i.ok ? 0 : 1;
        return n;
    }
    [[nodiscard]] const ReferenceMapItem *find(std::string_view name) const noexcept
    {
        for (const auto &i : items)
            if (i.name == name)
                return &i;
        return nullptr;
    }
};

// Where the content of an item stands, read from the document: its brushes, meshes, volumes and entity origins, or what
// its script makes. `measured` is false when a model whose size the document does not hold is part of it.
struct ReferenceContent
{
    Vec3 low, high;
    bool measured = true;
};
// Models of the RUI exhibits whose measured bounds do not reach down to their floor, 1 line each.
std::vector<std::string> reference_floating_models(const Document &document, const ReferenceMapReport &report);
// 1 line per label that cuts into something drawn, is under the ground, or covers another label.
// Everything counts as it is drawn: whole models, and surfaces with what their material moves them.
std::vector<std::string> reference_sign_faults(const Document &document, const ReferenceMapReport &report);
// False when nothing of the item is in the map.
bool reference_content(const Document &document, const ReferenceMapReport &report, std::string_view item,
                       ReferenceContent &content);

// Authors the reference map into `editor` (which should hold a fresh document). Returns false with `error`
// only when the profile cannot be read or the base layout cannot be placed; individual items that cannot
// be resolved are recorded in `report` with ok=false and a reason. Never blocks on async catalogs: data
// that is still loading is reported as unresolved with that reason.
bool author_reference_map(Editor &editor, ReferenceMapReport &report, std::string &error);

// Applies catalog-dependent items (materials, models, effects, audio, NPC, decal, sky) once their background
// data is ready. Call every frame on the editing thread with the editor passed to author_reference_map; returns
// true when it changed the document this call (caller rebuilds the view). Cheap when nothing is pending.
bool reference_map_poll(Editor &editor);
// True while some item of the last run still waits for catalog data.
bool reference_map_pending();
// Items of the last run on `editor` that are settled, of all it has. False when none is waiting any more.
bool reference_map_progress(const Editor &editor, std::size_t &done, std::size_t &total);
// "item: reason" for every settled item of the open default map that could not be placed.
std::vector<std::string> reference_map_problems(const Editor &editor);

// Profile location (foundation/profiles/rebuild/reference-map.json next to the executable's data root).
std::filesystem::path reference_map_profile_path();

// Last report produced by Editor::start_map() (empty before the first call). UI thread only.
const ReferenceMapReport &last_reference_map_report();
} // namespace rsr::map
