#pragma once
#include "formats/map_audio_library.hpp"
#include "formats/map_document.hpp"
#include "formats/audio.hpp"
#include "foundation/map_audio_script.hpp"
#include "foundation/map_parallel.hpp"
#include <functional>
#include <future>
#include <map>
#include <optional>
#include <span>
#include <unordered_map>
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
    // Game list the value is picked from: "environment", "soundscape" or none.
    std::string_view source{};
    // What the game does with the value, shown under the field.
    std::string_view note{};
    // Rarely needed: shown in the panel's last fold.
    bool more{};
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
    std::string_view note{}; // what the game does with the class when that is not obvious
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
    // The sound of the event as the game plays it. Throws when no installed bank can give it.
    AudioClip clip(std::string_view event);

  private:
    struct Bank
    {
        Package package;
        std::map<std::uint64_t, std::size_t> events;
    };
    Bank &bank(std::size_t at);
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
    rsr::map::Task<sound_script::Results> script_job;
    std::map<std::uint64_t, std::vector<std::size_t>> event_ids;
    std::uint32_t variant_seed{};
    bool dirty{};
    std::shared_ptr<Package> bank;
    rsr::map::Task<std::shared_ptr<Package>> bank_job;
    rsr::map::Task<std::pair<AudioClip, float>> preview_job; // the clip and the level it is played at
    std::string queued_preview;                           // asked for while another one was loading
    std::unique_ptr<AudioPlayer> player;
    std::vector<std::size_t> event_indices;
    std::size_t event_index{SIZE_MAX};
    // Viewport placement is armed (click a surface, or drag a box for volume classes).
    bool placing{};
    rsr::map::Task<AudioEventCatalog> catalog_job;
    AudioEventCatalog catalog;
    bool catalog_started{};
    std::string browse_key; // the key the open list fills; the list takes the whole panel while it is open
    std::string browse_filter;
    bool browse_top{};  // the panel shows other content, so it starts at its top
    bool whole_map{};   // the tab with what belongs to the whole map, not to 1 sound
    int browse_source{}, browse_repeat{}; // sound events or soundscapes; every event, loops, one shot or used here
    std::string browse_group;             // first word of the event names shown; empty shows all
    // Loudness over time of the events the sound list has shown, decoded 1 at a time while they are in view.
    struct Waves
    {
        AudioEventCatalog catalog;
        AudioEventProbe probe{catalog};
        explicit Waves(AudioEventCatalog c) : catalog(std::move(c)) {}
    };
    std::shared_ptr<Waves> wave_reader;
    rsr::map::Task<std::tuple<std::uint64_t, std::vector<float>, std::string>> wave_job;
    std::unordered_map<std::uint64_t, std::vector<float>> waves; // empty when the event could not be decoded
    std::unordered_map<std::uint64_t, std::string> wave_errors;    // and why
    std::string wave_wanted;
    std::filesystem::path game_folder; // the game the lists below were read from
    std::uint64_t reads{};             // counts finished reads of those lists
    // Soundscapes and environments of the installed game (zones.folder overrides where they are read).
    rsr::map::Task<audio_zones::Library> library_job;
    audio_zones::Library library;
    bool library_started{};
    // How each event of the installed banks plays, by sound id.
    using Playback = std::unordered_map<std::uint64_t, MilesEventPlayback>;
    rsr::map::Task<std::pair<Playback, std::vector<std::string>>> playback_job;
    Playback playback;
    std::vector<std::string> playback_errors;
    bool playback_started{};
};
enum class MapAudioAction
{
    None,
    Selected,
    Changed
};
// kinds draws the list of classes to place, given the class in use, and returns the one that was clicked.
MapAudioAction draw_map_audio_panel(Editor &, MapAudioPanelState &, Vec3, bool can_edit,
                                    const std::function<std::string(std::string_view)> &kinds);
// Play behavior of an event in the installed banks; null while they are read or when no bank has it.
const MilesEventPlayback *audio_event_playback(const MapAudioPanelState &, std::string_view event);
// Reads the installed soundscapes and environments again, from zones.folder when it is set.
void read_audio_library(MapAudioPanelState &);
bool draw_audio_zones(Editor &, MapAudioPanelState &, bool can_edit);
void test_map_audio_compile();
}
