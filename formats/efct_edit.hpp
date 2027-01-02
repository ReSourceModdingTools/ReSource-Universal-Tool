#pragma once
// EFCT creator/editor core (Season 3 Apex EFCT v2). Data-driven: operator fields come from the
// generated profile modules/RePort/porting/efct_s3_operator_schemas.json and element header fields from
// modules/RePort/porting/efct_s3_container_schema.json.
// The in-memory document is rsr::EfctDefinition (rsr/efct.hpp); this layer adds typed access,
// structural edits, undo, interchange JSON round-trip, templates and a standalone RPak writer.
#include "formats/efct.hpp"
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

namespace rsr::efct_edit
{

// ---- schema -------------------------------------------------------------------------------
// Value kinds map the profile's struct-format codes: f float, i int32, I uint32, B bool(u8),
// 3f vec3, 4B rgba8, Ns fixed string / relocated payload string.
enum class FieldKind
{
    Float,
    Int,
    UInt,
    Bool,
    Vec3,
    Vec4,
    Rgba8,
    String,
    Pad,
    Guid,
    Pointer
};
struct FieldSchema
{
    std::string name;
    FieldKind kind = FieldKind::Float;
    std::uint32_t offset = 0, size = 0; // payload offset (operators) or header offset (elements)
    int profile_kind = 0;               // raw profile kind id (2,3,4,5,8,10...)
    std::string default_text;           // profile default rendered as text
    bool editable = true;               // false for pointers/counts/padding the writer owns
    std::string meaning;                // header fields: spec meaning text (tooltip)
    // Additions (source compatible):
    bool relocated = false; // String stored as a relocated payload pointer (EfctOperator::payload_strings)
    // Record prefix field (Schema::prefix_fields()): offset is relative to the start of the record,
    // i.e. EfctOperator::prefix[0] (common block +0x20..+0x5F, initializer +0x60, renderer +0x60..+0x9B).
    // read_field/write_field route in_prefix fields to EfctOperator::prefix, all others to ::payload.
    bool in_prefix = false;
    int group = -1; // prefix field restricted to one group (0 initializers, 2 renderers); -1 all
};
// Group indices follow EfctElement::groups (efct.cpp order):
// 0 initializers, 1 operators, 2 renderers, 3 emitters, 4 forces, 5 constraints.
inline constexpr const char *kGroupNames[6] = {"Initializers", "Operators", "Renderers",
                                               "Emitters",     "Forces",    "Constraints"};
struct OperatorSchema
{
    std::string name;                   // canonical EFCT class name ("Alpha Fade In Random")
    int group = 0;                      // EfctElement::groups index
    std::uint16_t dictionary_index = 0; // record dict index used when writing (from corpus/profile)
    Bytes default_payload;              // profile defaultHex
    Bytes default_prefix;               // common record prefix (0x20..0x5F) defaults
    std::vector<FieldSchema> fields;
    std::string confidence; // high/medium/low
};
class Schema
{
  public:
    // Loads both profiles from the RUT root (directory holding modules/). Throws on failure.
    static const Schema &get(const std::filesystem::path &root = {});
    const OperatorSchema *find(std::string_view name, int group) const;
    std::vector<const OperatorSchema *> in_group(int group) const; // sorted by name
    const std::vector<FieldSchema> &header_fields() const;         // element header (0x140)
    const std::vector<FieldSchema> &prefix_fields() const;         // common record prefix
    bool loads_in_engine(std::string_view name, int group) const;  // false => dropped at load
    std::vector<OperatorSchema> operators;
    std::vector<FieldSchema> header, prefix;
};

// ---- typed values -------------------------------------------------------------------------
struct Value
{
    FieldKind kind = FieldKind::Float;
    double f[4]{}; // Float/Int/UInt/Bool use f[0]; Vec3 f[0..2]; Rgba8 f[0..3] 0..255
    std::string s; // String
};
Value default_value(const FieldSchema &); // parsed default_text
Value read_field(const FieldSchema &, const EfctOperator &);
void write_field(const FieldSchema &, EfctOperator &, const Value &);
Value read_header(const FieldSchema &, const EfctElement &);
void write_header(const FieldSchema &, EfctElement &, const Value &);

// ---- structural edits ---------------------------------------------------------------------
EfctOperator make_operator(const OperatorSchema &); // defaults from profile, without an ID
// Gives an operator the first ID of its kind that nothing in the element has: made from the names of both and a number.
void identify_operator(const EfctElement &, EfctOperator &);
EfctElement make_element(std::string name);         // header defaults (engine defaults)
EfctDefinition make_definition(std::string name);   // one element, no operators
// Element that a new child link of `element` can point at without a loop: the next one it has no link to, else the next
// one at all. Empty when every other element leads back to it.
std::optional<std::uint32_t> child_target(const EfctDefinition &, std::size_t element);
// `name`, or `name` with the first number that is not taken.
std::string free_name(const std::string &name, const std::set<std::string> &taken);
// Gives an element another name, with the IDs that belong to it.
void rename_element(EfctElement &, std::string name);
// Copies an effect or an element under names and IDs that nothing in `open` has: the game keeps only the 1st asset of an
// ID and the 1st element of a name.
EfctDefinition duplicate_effect(const EfctDefinition &, std::span<const EfctDefinition> open);
EfctElement duplicate_element(const EfctElement &, std::span<const EfctDefinition> open);
EfctElement new_element(const EfctDefinition &, std::span<const EfctDefinition> open); // for this effect
void sync_header(EfctElement &);                    // name/material/max particles/counts -> header bytes
void sync_operator(EfctOperator &);                 // prefix descriptor (+2 bytes,+8 offset,+10 total) from sizes
// What the encoder writes: element order kept as given (shipped effects.rpak stores parents
// before children), dictionary indices = operator names in first-use order (element, group,
// operator). Validates the child graph; throws on cycles/bad indices/depth.
void normalize_for_pack(EfctDefinition &);
// The game registers the elements of a package in table order and finds each child by its element
// name at once; a child that is not registered yet crashes the game (r5apex 0x140b118fa). Shipped
// packages store parents first because each child is also an effect of its own earlier in the table.
// `registered` holds the element names registered before `d`. An order that loads is kept; any other
// is changed to children before parents (names, links and timing stay). Then the names of `d` are
// added to `registered`. Every package writer calls this. Returns whether the order changed.
bool order_for_registration(EfctDefinition &d, std::set<std::string> &registered);

// ---- diagnostics --------------------------------------------------------------------------
struct Issue
{
    int severity = 0; // 0 info, 1 warn, 2 error
    int element = -1, group = -1, op = -1;
    std::string text;
};
// Dropped-at-load ops, bad child indices, sizes, no renderer...
std::vector<Issue> validate(const EfctDefinition &);

// ---- undo ---------------------------------------------------------------------------------
// An effect that is open in the editor.
struct OpenEffect
{
    EfctDefinition def;
    std::filesystem::path source; // package it was opened from; empty for a new effect and for one from JSON
};
// 1 timeline over all open effects, so adding and removing an effect are steps like any edit. Steps share the effects
// they did not change.
class History
{
  public:
    struct Entry
    {
        std::uint64_t id = 0; // the same effect keeps its ID through every edit
        OpenEffect effect;
    };
    // The open effects as they are at 1 moment: taken when a save starts, handed to mark_saved when it is done.
    struct Snapshot
    {
        std::uint64_t document = 0;
        std::vector<std::shared_ptr<const Entry>> effects;
        bool whole = true; // false once effects were taken out because the save leaves them unwritten
    };
    void reset(std::span<const OpenEffect>, bool saved); // another document: nothing to undo
    void edit(std::size_t index, const OpenEffect &, std::string label); // call after each edit
    void add(std::span<const OpenEffect>, std::string label);            // behind the last effect
    void remove(std::size_t index, std::string label);
    bool can_undo() const;
    bool can_redo() const;
    bool undo(); // false when there is nothing to undo; effects() and changed() then describe the new state
    bool redo();
    std::string undo_label() const, redo_label() const;
    std::vector<OpenEffect> effects() const;
    std::size_t changed() const; // effect the last step, undo or redo touched
    Snapshot snapshot() const;
    void mark_saved(const Snapshot &); // ignored when another document was opened since
    bool unsaved() const;              // the open effects differ from what was last written or opened
    bool unsaved(std::size_t index) const;

  private:
    struct Step
    {
        std::string label;
        std::vector<std::shared_ptr<const Entry>> effects;
        std::size_t changed = 0;
    };
    const std::vector<std::shared_ptr<const Entry>> &now() const;
    void push(std::vector<std::shared_ptr<const Entry>>, std::string label, std::size_t changed);
    std::vector<Step> steps_{Step{}};
    std::map<std::uint64_t, std::shared_ptr<const Entry>> saved_;
    std::size_t at_ = 0, changed_ = 0;
    std::uint64_t document_ = 0;
};

// ---- interchange / packaging --------------------------------------------------------------
// resource-efct-pack-v1 (same schema the PCF converter and efct_pack.py use).
std::string to_pack_json(std::span<const EfctDefinition>);
std::vector<EfctDefinition> from_pack_json(std::string_view json);
// ---- encoder (shared by write_rpak and efct_rpak_patch) ----------------------------------
// Layout matches shipped S3 effects.rpak (validated asset-by-asset by `efct-encode-check`):
// one contiguous block per asset, allocated in this order:
//   40-byte data block (16-aligned) | effect name (align 1) | dictionary table (8) | dictionary
//   strings (align 1, first-use order) | element names (8 each) | 416-byte elements (8) |
//   materials (8 each; a non-empty fallback follows its material) | child tables (8) |
//   script tables (8) and script names (align 1) | operator tables (8; per element, groups 0..5) | records (8) | Emit Decal strings (8).
// Empty strings (fallback, empty material/name) point at the effect name's terminating NUL.
// Header: +0x18 children ptr (null when none), +0x20 scripts ptr (null when none), +0x28 u32 child count,
// +0x2C u32 script count; string blocks {ptr,size,1,size}.
struct EfctAllocation
{
    std::uint32_t offset = 0, size = 0;
    const char *kind = "";
};
struct EncodedEfct
{
    Bytes data;                              // the asset's block; data block at offset 0; size padded to 16
    std::vector<std::uint32_t> pointers;     // offsets of 8-byte PagePtr fields {u32 page, u32 offset} in `data`;
                                             // page=0 and offset relative to `data` until placed
    std::vector<EfctAllocation> allocations; // allocation map (diagnostics)
};
EncodedEfct encode_efct_asset(const EfctDefinition &);
// Data pages: assets are appended at 16-byte boundaries; a non-empty page takes another asset
// only while it stays <= 64 KiB (larger assets get a page of their own), as effects.rpak does.
inline constexpr std::size_t kEfctDataPageLimit = 0x10000;
inline constexpr std::size_t kEfctHeadsPerPage = 4095; // 65520-byte head pages in effects.rpak
bool efct_page_fits(std::size_t page_bytes, const EncodedEfct &);
// Appends `e` to `page_bytes` (16-aligned) as page `page`, rebasing its pointers; appends the
// page-relative pointer field offsets to `pointer_fields`. Returns the data block offset.
std::uint32_t place_efct_asset(const EncodedEfct &e, std::uint32_t page, Bytes &page_bytes,
                               std::vector<std::uint32_t> &pointer_fields);
// 16-byte asset head: {PagePtr data block, u64 data block count = 1}.
Bytes efct_head(std::uint32_t page, std::uint32_t offset);

// Standalone RPak8 containing only these EFCT assets: head segment (flags 0x40, align 8) and data
// segment (flags 0x43, align 16) like effects.rpak; head pages of <=4095 heads, data pages per
// kEfctDataPageLimit.
// Throws with the names of 2 effects that have 1 asset ID, or of an effect without one.
void check_asset_ids(std::span<const EfctDefinition>);
Bytes write_rpak(std::span<const EfctDefinition>);
void save_rpak(std::span<const EfctDefinition>, const std::filesystem::path &);
// Templates: modules/RePort/porting/efct_templates/*.json (resource-efct-pack-v1 documents).
struct Template
{
    std::string id, title, description;
    std::filesystem::path file;
    std::string summary;  // a few words for a list
    int order = 0;        // place in a list
    bool empty = false;   // holds no operators
};
std::vector<Template> templates(const std::filesystem::path &root = {});
EfctDefinition instantiate(const Template &, std::string name);
// Every definition of the template document, renamed consistently (first = root/primary).
std::vector<EfctDefinition> instantiate_all(const Template &, std::string name);

// efct-new / efct-pack / efct-unpack / efct-templates / efct-encode-check
int run_cli(std::span<const std::wstring> args);
void test_efct_edit(); // self-test family "efct-edit"
}
