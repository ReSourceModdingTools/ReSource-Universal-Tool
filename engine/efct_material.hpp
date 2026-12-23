#pragma once
#include "foundation/core.hpp"
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <d3d11.h>
namespace EfctPreviewDraw
{
struct SnapshotBatch;
}
namespace rsr
{
struct EfctMaterialFacade;
enum class EfctMaterialKind
{
    Sprite,
    Trail
};
struct EfctMaterialBinding
{
    struct Impl;
    std::shared_ptr<const Impl> implementation;
    std::uint64_t material_guid = 0, texture_guid = 0;
    std::string name, blocker;
    bool modern_sprite = false, native_pixel_program = false, depth_feather_used = false;
    explicit operator bool() const { return implementation && blocker.empty(); }
    // Caller separately proves CPU geometry, view, visibility and sorting admission.
    void bind(EfctPreviewDraw::SnapshotBatch &batch) const;
    const EfctMaterialFacade &facade() const;
    // Match the exact normalized authored reference and sprite/trail family.
    // No package parsing or GPU allocation occurs in this identity check.
    bool matches_reference(std::string_view reference, EfctMaterialKind kind) const;
};
class EfctMaterialLibrary
{
    struct Impl;
    std::shared_ptr<Impl> implementation;

  public:
    // Immutable borrowed packages MUST outlive library and resolved bindings.
    EfctMaterialLibrary(std::span<const Package> packages, ID3D11Device *device);
    EfctMaterialBinding resolve(std::string_view reference, EfctMaterialKind kind = EfctMaterialKind::Sprite);
};
// efct_material_sequence_spans (CPU sheet span lookup) is declared in rsr/efct.hpp.
void test_efct_material();
}
