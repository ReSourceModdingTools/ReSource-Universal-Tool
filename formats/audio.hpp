#pragma once
#include "foundation/core.hpp"
namespace rsr
{
// Miles v40 bank format facts (same values as modules/ReAudition/audio_authoring/audio_profiles.json bank_format).
struct MilesBankProfile
{
    // Rate the game's Miles mixer renders at; used only when no clip supplies a rate.
    static constexpr std::uint32_t mix_rate = 48000;
    // Authoring gain range the v40 packer accepts for actions and buses.
    static constexpr float gain_db_min = -96, gain_db_max = 12;
    // Largest combined playback delay the v40 packer writes into the Play action float field.
    static constexpr float delay_ms_max = 600000;
};
struct AudioClip
{
    std::string name;
    std::uint32_t sample_rate = 0;
    std::uint16_t channels = 0;
    std::vector<std::int16_t> samples;
    std::vector<std::string> warnings;
    double duration() const;
};
AudioClip decode_wav(std::span<const std::uint8_t>, std::string_view name = {});
Bytes encode_wav(const AudioClip &);
ExportResult export_audio(const AudioClip &, std::string_view name);
Package open_audio_package(const fs::path &);
std::vector<bool> audio_silent_events(const Package &);
AudioClip audio_clip(const Package &, const Asset &);
ExportResult export_audio_asset(const Package &, const Asset &, bool raw = false);
// Optional user-owned codec module. No licensed decoder binaries are bundled.
// Empty path leaves Miles decoding disabled. The adapter rejects unknown ABIs.
void set_audio_codec_path(const fs::path &);
fs::path audio_codec_path();
// Find only ABI-verified game-owned codecs at bounded locations near a bank.
fs::path find_audio_codec(const fs::path &bank);
bool auto_configure_audio_codec(const fs::path &bank);
std::vector<Asset> miles_source_assets(const Package &);
AudioClip decode_miles_source(const Package &, const Asset &);
// Miles v13 (TF|2) BCF stream, decoded with the Bink Audio driver found near the bank.
AudioClip decode_miles_legacy_source(std::span<const std::uint8_t> bcf, const std::filesystem::path &bank,
                                     const std::string &name);
AudioClip decode_miles_event(const Package &, const Asset &);
AudioClip decode_miles_event(const Package &, const Asset &, std::uint32_t variant_seed);
// Whether any source the event can choose decodes to a nonzero sample. An event may play sources that hold only zero
// samples (audio_silent_events sees a source there). Throws when no source is audible and 1 could not be decoded.
bool miles_event_audible(const Package &, const Asset &);
// Level of the loudest source the event can choose: RMS of its decoded samples as a fraction of full scale, times the
// authored gain of its layer. 0 = only zero samples. Throws when nothing is audible and 1 source could not be decoded.
double miles_event_level(const Package &, const Asset &);
using MilesEventChoices = std::vector<std::vector<std::pair<std::uint32_t, double>>>;
// 1 simultaneous Play layer: weighted source choices plus its authored level as a linear gain
// (Play action gain_db at +0x3C combined with the layer gain_db at layer +8).
struct MilesPlayLayer
{
    std::vector<std::pair<std::uint32_t, double>> choices;
    double gain = 1;
};
using MilesEventLayers = std::vector<MilesPlayLayer>;
bool miles_event_plays_sound(const Package &p, const Asset &a);
MilesEventLayers resolve_miles_event_layers(const Package &, const Asset &);
MilesEventChoices resolve_miles_event_sources(const Package &, const Asset &);
// The actions of a stored event, unpacked to their raw size.
Bytes miles_event_actions(std::span<const std::uint8_t> packed, std::size_t raw);
// Miles v40 event action stream shared by decode, silent-event and export paths. An action's byte length:
// kind 10 is 1 word, every other kind states its word count at +2; throws when it crosses the data.
std::uint64_t miles_v40_action_length(View data, std::uint64_t at);
// Weighted (source id, preview weight) leaves of each selector layer of the Play action at [at, at + length);
// selector children are relative to their layer's selector root. Throws on an invalid tree.
MilesEventChoices miles_v40_play_choices(View data, std::uint64_t at, std::uint64_t length);
// The same layers with their authored linear gain.
MilesEventLayers miles_v40_play_layers(View data, std::uint64_t at, std::uint64_t length);
ExportResult export_miles_source(const Package &, const Asset &, bool raw = false);
struct AudioMixPart
{
    AudioClip clip;
    double start_seconds = 0;
    float gain = 1;
};
// Deterministic linear resampling, channel mapping, offset/gain and saturating
// mix. No device or native codec is required for this operation. A zero rate or
// channel count takes the highest rate/channel count among the parts.
AudioClip mix_audio_clips(std::span<const AudioMixPart>, std::uint32_t sample_rate = 0, std::uint16_t channels = 0);
// Optional RAD Audio v1 C-ABI module, selected directly or paired with the
// configured Bink driver. The licensed decoder implementation is external.
AudioClip decode_rada_audio(std::span<const std::uint8_t>, const fs::path &module, std::string_view name = {});
// Factor that brings a clip to the loudness all previews share, without clipping its loudest sample.
float preview_level(const AudioClip &);
// Volume every new player starts with, 0 to 1. Kept in the settings once it was changed with save.
float preview_volume();
void preview_volume(float gain, bool save);
class AudioPlayer
{
    class Impl;
    std::unique_ptr<Impl> impl_;

  public:
    AudioPlayer();
    ~AudioPlayer();
    AudioPlayer(const AudioPlayer &) = delete;
    AudioPlayer &operator=(const AudioPlayer &) = delete;
    // level scales the samples; preview_level() gives the one that makes sounds equally loud.
    void play(const AudioClip &, float level = 1);
    void pause();
    void resume();
    void stop();
    bool playing() const;
    bool paused() const;
    bool finished() const;
    double position() const;
    void volume(float gain);
    void seek(double seconds);
    void looping(bool enabled);
    bool looping() const;
    float volume() const;
};
void test_audio();
}
