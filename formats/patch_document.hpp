#pragma once
#include "foundation/core.hpp"
#include <optional>
#include <variant>

namespace rsr
{
enum class PatchKind
{
    boolean,
    integer,
    real,
    string,
    script,
    asset_reference
};
using PatchValue = std::variant<bool, std::int64_t, std::uint64_t, float, std::string>;
struct PatchField
{
    std::uint64_t asset_guid = 0;
    std::string asset_name, name, original_text, text;
    PatchKind kind = PatchKind::string;
    std::size_t capacity = 0;
    bool growable = false, streamed = false, changed = false;
    std::optional<std::uint64_t> reference_guid;
};
struct PatchDraft
{
    std::size_t field = 0;
    PatchKind kind = PatchKind::string;
    std::string text, error;
    std::optional<PatchValue> value;
    bool valid = false, changed = false;
};
struct EditedPackage;
class PatchDocument
{
    class Impl;
    std::unique_ptr<Impl> impl_;

  public:
    PatchDocument();
    ~PatchDocument();
    PatchDocument(PatchDocument &&) noexcept;
    PatchDocument &operator=(PatchDocument &&) noexcept;
    PatchDocument(const PatchDocument &) = delete;
    PatchDocument &operator=(const PatchDocument &) = delete;
    void open(const fs::path &path); // v7/v8 standalone or complete chain; failure preserves current document
    const fs::path &source() const;
    const std::vector<PatchField> &fields() const;
    std::span<const std::size_t> field_indices(std::uint64_t asset_guid) const;
    const std::vector<std::string> &notes() const;
    std::vector<PatchDraft> drafts() const;
    bool stage(std::size_t field, std::string_view text); // invalid text remains a draft and blocks all saves
    void reset(std::size_t field);
    std::size_t change_count() const;
    bool has_invalid_drafts() const;
    fs::path save_copy(const fs::path &directory);
    fs::path overwrite_original(); // explicit caller action; returns verified backup path
    // The package with the staged changes, for formats/package_edit: its next patch file holds only what changed.
    // Changes in a STARPAK are refused, a patch file cannot hold them.
    EditedPackage edited() const;
    static std::size_t maximum_text_bytes();
};
void test_patch_document();
}
