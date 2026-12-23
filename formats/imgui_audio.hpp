#pragma once
#include "formats/audio.hpp"
#include "foundation/audio_preview_meter.hpp"
namespace rsr
{
// Authored Alpha source-preview controls adapted to the original PCM player.
class ImGuiAudioPanel
{
    const AudioClip *selected_ = nullptr;
    AudioPreviewMeter meter_;
    float level_db_ = -60, peak_db_ = -60, peak_hold_ = 0, clip_hold_ = 0;
    double previous_position_ = 0;
    void level(const AudioClip &, AudioPlayer &, bool reset);

  public:
    void draw(const AudioClip &, AudioPlayer &, bool focused = true);
    void reset();
};
}
