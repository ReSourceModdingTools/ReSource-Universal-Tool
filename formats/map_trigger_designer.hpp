#pragma once
#include "formats/map_document.hpp"
#include <map>
#include <span>
#include <filesystem>

namespace rsr::map
{
enum class TriggerFieldKind
{
    Boolean,
    Integer,
    Real,
    Identifier,
    FlagList,
    Choice,
    Text,
    Vector
};
struct TriggerFieldSpec
{
    std::string_view key, label, description, suggested_value;
    TriggerFieldKind kind{};
    double minimum{}, maximum{};
    std::span<const std::string_view> choices{};
};
struct TriggerClassSpec
{
    std::string_view classname, label, description, evidence;
    std::span<const TriggerFieldSpec> fields;
};
// S3 factory and client catalog. Advanced script editorclasses and
// generated model/*coll data are not arbitrary editable key/value fields.
std::span<const TriggerClassSpec> trigger_catalog();
const TriggerClassSpec *find_trigger_class(std::string_view classname);
struct TriggerDraft
{
    std::string label{"New trigger"}, classname{"trigger_multiple"};
    Vec3 minimum{-64, -64, 0}, maximum{64, 64, 128};
    std::map<std::string, std::string> properties;
    std::vector<std::pair<std::string, std::string>> outputs;
};
enum class TriggerTemplateReadiness
{
    ServerScript, // the map's server script creates it
    NativeAabbExperimental
};
struct TriggerTemplateSpec
{
    std::string_view id, label, classname, description, evidence;
    std::span<const std::string_view> requirements;
    TriggerTemplateReadiness readiness{TriggerTemplateReadiness::NativeAabbExperimental};
};
std::span<const TriggerTemplateSpec> trigger_templates();
bool make_trigger_template(std::string_view id, TriggerDraft &output, std::string &error);
bool validate_trigger_draft(const TriggerDraft &, std::string &error);
// Gives the draft a class and the start values of that class. True on a class change, or when an empty draft got the
// start values of the class it has; other same-class selections are a no-op. What the author set survives a change.
bool set_trigger_draft_class(TriggerDraft &, std::string_view classname, std::string &error);
bool serialize_trigger_draft(const TriggerDraft &, std::string &output, std::string &error);
bool parse_trigger_draft(std::string_view input, TriggerDraft &output, std::string &error);
bool read_trigger_draft_file(const std::filesystem::path &, TriggerDraft &, std::string &error);
bool write_trigger_draft_file(const std::filesystem::path &, const TriggerDraft &, std::string &error);
// Checks the actual native AABB collector/encoder. This is offline compilation
// admission, separate from runtime touch, script behavior and game acceptance.
bool trigger_native_export_readiness(const TriggerDraft &, std::string &error);
struct TriggerFlagConnection
{
    std::string flag;
    std::vector<ObjectId> setters, clearers, conditions;
};
// Metadata links through the reviewed TriggerInit flag keys, not arbitrary
// entity inputs. Bounded and transactional; does not execute scripts.
bool inspect_trigger_flag_connections(const Document &, std::vector<TriggerFlagConnection> &, std::string &);
struct MapTriggerDesignerState
{
    TriggerDraft draft;
    std::string search, status;
    std::string trigger_link_suffix;
    bool dirty{};
    std::uint64_t template_generation{};
    std::filesystem::path draft_path;
    bool confirm_open{};
    std::string pending_template;
    std::string active_template;
    ObjectId editing_entity{}, pending_edit{};
    std::uint64_t editing_revision{};
    std::uint64_t flag_links_revision{~std::uint64_t{0}};
    std::vector<TriggerFlagConnection> flag_links;
    std::string flag_links_error;
};
enum class TriggerTemplateApplyResult
{
    Failed,
    NeedsConfirmation,
    Applied
};
TriggerTemplateApplyResult request_trigger_template(MapTriggerDesignerState &, std::string_view id,
                                                    bool discard_approved, std::string &error);
enum class TriggerDesignerAction
{
    None,
    SaveDraft,
    LoadDraft,
    PlaceDraft,
    MovePreviewToView,
    FramePreview,
    UpdatePlaced
};
// Host retains state and handles explicit file dialogs. A saved draft is not
// placed in the map and cannot affect game files or map compilation.
TriggerDesignerAction draw_map_trigger_designer(MapTriggerDesignerState &, bool can_place = false,
                                                std::string_view placement_status = {});
// Complete host panel: explicit Save/Open dialogs and dirty-load confirmation.
TriggerDesignerAction draw_map_trigger_designer_panel(MapTriggerDesignerState &, bool can_place = false,
                                                      std::string_view placement_status = {}, Editor *editor = nullptr,
                                                      bool can_edit = true);
void test_map_trigger_designer();
void test_map_trigger_designer_ui();
}
