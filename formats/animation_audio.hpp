#pragma once
#include "formats/animation_preview.hpp"
#include "formats/audio.hpp"
namespace rsr
{
struct AnimationAudioCue
{
    float cycle = 0;
    std::string name;
    bool stop = false;
};
std::vector<AnimationAudioCue> animation_audio_cues(std::span<const AnimationEvent>);
std::vector<std::size_t> animation_audio_crossings(const std::vector<AnimationAudioCue> &, double start_cycle,
                                                   double advance_cycle, bool loop, bool initial);
fs::path find_animation_audio_bank(fs::path source);
// Adapted from our authored Alpha animation_audio.h: async preparation, exact
// weighted alternatives, independent overlapping voices and stale-key guards.
class AnimationAudioPlayer
{
    class Impl;
    std::unique_ptr<Impl> impl_;

  public:
    AnimationAudioPlayer();
    ~AnimationAudioPlayer();
    AnimationAudioPlayer(const AnimationAudioPlayer &) = delete;
    AnimationAudioPlayer &operator=(const AnimationAudioPlayer &) = delete;
    bool prepare(std::string key, const fs::path &bank, const std::vector<AnimationAudioCue> &cues);
    void tick(const std::vector<AnimationAudioCue> &, double before_seconds, double after_seconds,
              double duration_seconds, double advance_seconds, bool playing, bool looping, float volume = .5f);
    void clear();
    void stop();
    std::string status() const;
    std::size_t ready_events() const;
};
void test_animation_audio();
}
