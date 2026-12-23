#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <filesystem>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace rsr::map
{

// Raw datamap type IDs (profile field_types). The key conversion paths share
// handlers for 1/16 and 2/19. Keep the IDs distinct even for identical editors.
enum class S3FieldType : std::uint8_t
{
    Void = 0,
    Float = 1,
    String = 2,
    Vector3 = 3,
    Integer = 5,
    Boolean = 6,
    Short = 7,
    Byte = 8,
    Color = 9,
    Custom = 11,
    Float16Id = 16,
    String19Id = 19,
    Unknown = 255
};

struct S3EntityField
{
    std::string_view name;
    std::string_view member;
    std::string_view declared_by;
    S3FieldType type;
    std::uint32_t flags;
    std::uint64_t descriptor_va;
    // Explicit declaring constructor store only. Derived constructors and
    // Spawn can override this. Absence and an empty string remain distinct.
    std::optional<std::string_view> default_value{};
    std::uint64_t constructor_va{};

    constexpr bool is_key() const noexcept { return (flags & 4u) != 0; }
    constexpr bool is_input() const noexcept { return (flags & 8u) != 0; }
    constexpr bool is_output() const noexcept { return (flags & 16u) != 0; }
};

struct S3EntityClass
{
    std::string_view classname;
    std::string_view native_class;
    std::string_view datamap;
    std::uint64_t registration_va;
    std::uint64_t datamap_va;
    // Derived first, including scalar embedded maps and inherited fields.
    // Preserve duplicate names and roles. Filter by role before matching.
    std::span<const S3EntityField> fields;
};

// Process-lifetime views of the classes in the installed game's executable, sorted by ASCII
// case-insensitive classname. Empty when no game is found.
// Registration alone does not establish suitable geometry or spawnability.
std::span<const S3EntityClass> rb_entity_schema_s3();
// Why the class list is empty, in words for the user; empty when it is loaded.
std::string_view rb_entity_schema_error_s3();
// The game folder the classes were read from.
bool rb_entity_game_in_s3(const std::filesystem::path &folder); // whether the folder holds the game
const std::filesystem::path &rb_entity_game_folder_s3();
const S3EntityClass *rb_find_entity_s3(std::string_view classname);
bool rb_is_output_s3(std::string_view classname, std::string_view key);
// One-line description of a class (schema classes and compile-time classes such as envmap_volume); empty if none.
std::string_view rb_entity_description_s3(std::string_view classname);
// Icon for a class from foundation/profiles/rebuild/entity-icons.json: an Icon enum name (empty when no rule
// matches) and whether to cross it out (a negating word such as "no", or the rule says so).
struct S3EntityIcon
{
    std::string_view icon;
    bool slash = false;
};
S3EntityIcon rb_entity_icon_s3(std::string_view classname);

// The key parser handles these outside the datamap. No native flags or
// defaults are implied. Names, types and roles come from the schema profile.
std::span<const std::string_view> rb_entity_special_keys_s3() noexcept;

struct S3SpecialKey
{
    std::string_view name;
    S3FieldType type{S3FieldType::String};
    bool world_fixed{};                            // guarded by the parser on the world entity
    bool position{};                               // the entity's world position key
    S3FieldType editor_type{S3FieldType::Unknown}; // narrower editor input than the parser type; Unknown = type
    bool server_only{};                            // parsed on the server entity only, not by the client parser
};
struct S3LinkKey
{
    std::string_view prefix, suffix_charset;
    std::size_t max_key_bytes{}, value_max_hex_digits{};
};
// Key-handling rules of the loaded build, from foundation/profiles/rebuild/entity-rules.json.
struct S3EntitySemantics
{
    std::string_view build_id, identity_key, world_class;
    std::span<const S3SpecialKey> special_keys;
    std::span<const std::string_view> bitmask_keys, map_output_blocked_inputs;
    S3LinkKey link;
};
const S3EntitySemantics &rb_entity_semantics_s3();
// Editor type of a field: the descriptor type unless the parser converts the text.
S3FieldType rb_field_type_s3(const S3EntityField &field);
const S3SpecialKey *rb_special_key_s3(std::string_view key);
bool rb_is_bitmask_key_s3(std::string_view key);
bool rb_is_world_class_s3(std::string_view classname);
bool rb_is_identity_key_s3(std::string_view key);
bool rb_is_position_key_s3(std::string_view key);
bool rb_map_output_blocked_s3(std::string_view input);

// Class kinds (profile "class_kinds"): game roles such as trigger_volume, sky_camera,
// player_start. False for every kind when no profile is installed.
bool rb_class_is_s3(std::string_view kind, std::string_view classname);
// Exact class names listed for a kind; the first is the class the editor creates.
std::span<const std::string_view> rb_class_names_s3(std::string_view kind);
std::string_view rb_class_of_kind_s3(std::string_view kind);

// Editor key rows (profile "class_keys") and notes (profile "class_notes").
struct S3ClassKey
{
    std::string_view name;
    S3FieldType type{S3FieldType::Unknown}; // Unknown: name suggestion without a verified type
    std::string_view source, hint, role;    // role: editor meaning of the key, e.g. default_animation
    std::string_view value;                 // written when the editor places the class; empty = none
    bool extra{}, toggle{}, shortcut{}, suggest{true};
};
struct S3ClassNote
{
    std::string_view note, section; // section empty = class header
    // Shown when any `when` pair holds (or `when` is empty) and no `unless` pair holds.
    // A pair holds when the key's value equals the text, or is nonempty for "*".
    std::span<const std::pair<std::string_view, std::string_view>> when, unless;
};
std::vector<const S3ClassKey *> rb_class_keys_s3(std::string_view classname);
// Every row of this class that names the key, in profile order.
std::vector<const S3ClassKey *> rb_class_key_rows_s3(std::string_view classname, std::string_view key);
// Key of a class that has the given role; empty when none.
std::string_view rb_class_role_key_s3(std::string_view classname, std::string_view role);
// Key/value pairs the editor writes when it places this class (rows with "value").
std::vector<std::pair<std::string_view, std::string_view>> rb_class_placement_keys_s3(std::string_view classname);
std::vector<const S3ClassNote *> rb_class_notes_s3(std::string_view classname, std::string_view section = {});
// value(key) returns the entity's current value of key.
template <class Value> bool rb_class_note_applies_s3(const S3ClassNote &n, Value &&value)
{
    auto holds = [&](const auto &pair) {
        const auto v = value(pair.first);
        return pair.second == "*" ? !v.empty() : v == pair.second;
    };
    bool any = n.when.empty();
    for (const auto &pair : n.when)
        any = any || holds(pair);
    for (const auto &pair : n.unless)
        if (holds(pair))
            return false;
    return any;
}

} // namespace rsr::map
