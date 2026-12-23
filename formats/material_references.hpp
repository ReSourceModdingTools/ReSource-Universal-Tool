#pragma once
#include "foundation/core.hpp"
#include <map>
#include <memory>
#include <span>
#include <string>
#include <vector>
namespace rsr
{
// The materials of 1 package that share a shader type and a shader set, with the material that shows them best.
struct MaterialReferenceGroup
{
    std::string family, material;
    std::uint64_t shader_set = 0, guid = 0;
    std::size_t materials = 0;
    std::vector<std::uint64_t> textures; // bound texture GUIDs of `material`
};
struct MaterialReferencePackage
{
    std::uint64_t size = 0;
    std::int64_t modified = 0;
    std::vector<MaterialReferenceGroup> groups;
    std::vector<std::string> problems; // materials that could not be read
};
using MaterialReferencePackages = std::map<std::string, MaterialReferencePackage>; // by package path
// 1 game material for each shader type and shader set the installed game uses.
struct MaterialReference
{
    MaterialReferenceGroup group; // `materials` counts the copies in all packages
    fs::path package, shader_package;
    std::vector<fs::path> packages; // everything needed to draw it: `package` first
};
using MaterialReferences = std::vector<MaterialReference>;
MaterialReferencePackage material_reference_groups(const Package &);
// Ordered by shader type, then the most used shader set first, so the first of a type is its default.
MaterialReferences merge_material_references(const MaterialReferencePackages &);
// An absent, unreadable or older file gives an empty result, so everything is read from the game again.
MaterialReferencePackages load_material_reference_packages(const fs::path &file);
void save_material_reference_packages(const fs::path &file, const MaterialReferencePackages &);
// The library of the installed game. The first call starts making it in the background; it is made again when the
// installed asset index changes, and only new and changed packages are read. Null meanwhile, or with `why` set.
std::shared_ptr<const MaterialReferences> material_references(std::string *why = nullptr);
// The same library, waiting until it is up to date. Never on the UI thread, except for captures.
std::shared_ptr<const MaterialReferences> wait_material_references(std::string *why = nullptr);
struct MaterialReferencesStatus
{
    bool reading = false;
    std::size_t done = 0, total = 0; // packages
    std::uint64_t version = 0;       // counts the finished reads
    std::string failure, notice;     // why there is no library; what went wrong while it was made
};
MaterialReferencesStatus material_references_status();
}
