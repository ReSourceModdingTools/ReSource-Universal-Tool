#pragma once
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/map_document.hpp"
#include "formats/audio.hpp"
#include "foundation/map_audio_script.hpp"
#include <future>
#include <map>
#include <optional>
#include <span>
namespace rsr::map
{
enum class AudioFieldKind
{
    Text,
    Event,
    Target,
    Real,
    Integer,
    Boolean
};
struct AudioField
{
    std::string_view key, label, initial;
    AudioFieldKind kind;
};
// Roles of the classes in foundation/profiles/rebuild/audio-entities.json.
enum class AudioRole
{
    None,
    Emitter,
    Soundscape,
    Volume,
    Floor
};
struct AudioEntitySpec
{
    std::string_view classname, label, description;
    bool volume;
    std::span<const AudioField> fields;
    AudioRole role{};
    std::span<const std::string_view> event_keys, require_any;
    std::string_view require_message;
    std::optional<double> unlimited_radius;
};
// Property keys shared by the audio classes (native identity, floor-to-volume link).
struct AudioKeys
{
    std::string_view identity, floor_link, radius;
    std::span<const std::string_view> distances;
};
const AudioKeys &audio_keys();
const AudioEntitySpec *audio_role_class(AudioRole);
bool audio_role_is(std::string_view classname, AudioRole);
std::string_view audio_default_class();
// Event key the game client reads for an emitter class (its first event key); empty for other classes.
std::string_view audio_client_event_key(std::string_view classname);
std::span<const AudioEntitySpec> audio_entity_catalog();
const AudioEntitySpec *find_audio_entity(std::string_view);
bool audio_output_key(std::string_view);
struct AudioEntityDraft
{
    ObjectId linked_volume{};
    std::string classname{audio_default_class()};
    Vec3 origin{}, minimum{-64, -64, 0}, maximum{64, 64, 128};
    std::vector<std::pair<std::string, std::string>> properties;
};
AudioEntityDraft default_audio_entity(std::string_view, Vec3);
bool validate_audio_entity_draft(const AudioEntityDraft &, std::string &);
// Read-only check of every audio entity. With a warnings sink (build path) each problem is reported per entity and
// the entity is passed through unchanged; without one the first problem fails (editor callers).
bool validate_audio_entities(const Document &, std::string &,
                             std::vector<std::pair<ObjectId, std::string>> *warnings = nullptr);
bool place_audio_entity(Editor &, const AudioEntityDraft &, ObjectId &, std::string &);
bool inspect_audio_entity(const Document &, ObjectId, AudioEntityDraft &, std::string &);
bool edit_audio_entity(Editor &, ObjectId, const AudioEntityDraft &, std::uint64_t, std::string &);
struct AudioProfile
{
    std::string_view label, classname, help;
    std::span<const std::string_view> focus;
};
std::span<const AudioProfile> audio_profiles();
std::string_view audio_field_key(const AudioEntityDraft &, const AudioField &);
// Every Miles event name in the game's audio banks, indexed without loading sample data.
struct AudioEventCatalog
{
    sound_script::Results index;
    std::vector<std::string> names;
};
AudioEventCatalog index_game_audio_events();
enum class EventSound
{
    Audible,
    Silent,  // every source it can play holds only zero samples
    Missing, // in no installed bank
    Unknown  // in a bank, but a source could not be decoded (why says which)
};
// Decides by decoding the event from its installed bank. Banks open on first use; results are kept per event.
class AudioEventProbe
{
  public:
    explicit AudioEventProbe(const AudioEventCatalog &catalog) : catalog_(catalog) {}
    EventSound sound(std::string_view event, std::string *why = nullptr);
    // miles_event_level of the event; 0 unless it is Audible.
    double level(std::string_view event);

  private:
    struct Bank
    {
        Package package;
        std::map<std::uint64_t, std::size_t> events;
    };
    const AudioEventCatalog &catalog_;
    std::map<std::size_t, Bank> banks_;
    std::map<std::uint64_t, std::pair<EventSound, std::string>> known_;
    std::map<std::uint64_t, double> level_;
};
// Authored audio entities whose event plays only silence. Such an event is valid but is never heard as an ambient
// sound, and the game's own scripts use some of them to mute everything else.
std::vector<std::pair<ObjectId, std::string>> silent_audio_event_warnings(const Document &);
struct MapAudioPanelState
{
    audio_zones::Panel zones;
    AudioEntityDraft draft = default_audio_entity(audio_default_class(), {});
    ObjectId inspected{};
    std::uint64_t revision{};
    std::string status, bank_path, event_filter;
    const AudioProfile *profile{};
    bool discard_preview{};
    std::string reference_filter, preview_name, pending_preview_name, sound_script_text;
    std::string script_path, pending_reference;
    sound_script::Results script_events;
    std::future<sound_script::Results> script_job;
    std::map<std::uint64_t, std::vector<std::size_t>> event_ids;
    std::uint32_t variant_seed{};
    bool dirty{};
    std::shared_ptr<Package> bank;
    std::future<std::shared_ptr<Package>> bank_job;
    std::future<AudioClip> preview_job;
    std::unique_ptr<AudioPlayer> player;
    std::vector<std::size_t> event_indices;
    std::size_t event_index{SIZE_MAX};
    // Viewport placement is armed (click a surface, or drag a box for volume classes).
    bool placing{};
    std::future<AudioEventCatalog> catalog_job;
    AudioEventCatalog catalog;
    bool catalog_started{};
    std::string browse_key, browse_filter;
};
enum class MapAudioAction
{
    None,
    Selected,
    Changed
};
MapAudioAction draw_map_audio_panel(Editor &, MapAudioPanelState &, Vec3, bool can_edit = true);
bool draw_audio_zones(Editor &, MapAudioPanelState &, bool can_edit);
void test_map_audio_compile();
}
