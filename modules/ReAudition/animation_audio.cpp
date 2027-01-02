// Reuses the assistant-authored Alpha animation_audio.h scheduling/cache/voice
// contract. Stock Miles/RSX/miniaudio code is not incorporated; native sources
// are decoded by this application's original optional-codec adapter.
#include "formats/animation_audio.hpp"
#include "foundation/map_parallel.hpp"
#include <algorithm>
#include <cmath>
#include <future>
#include <map>
#include <random>
#include <set>
namespace rsr
{
std::vector<AnimationAudioCue> animation_audio_cues(std::span<const AnimationEvent> events)
{
    std::vector<AnimationAudioCue> out;
    for (const auto &e : events)
    {
        const bool play = e.name == "AE_CL_PLAYSOUND" || e.name == "AE_SV_PLAYSOUND",
                   stop = e.name == "AE_CL_STOPSOUND";
        if ((play || stop) && !e.options.empty())
            out.push_back({e.cycle, e.options, stop});
    }
    return out;
}
fs::path find_animation_audio_bank(fs::path source)
{
    for (auto dir = source.parent_path(); !dir.empty();)
    {
        auto candidate = dir / "audio" / "ship" / "general.mbnk";
        std::error_code error;
        if (fs::is_regular_file(candidate, error))
            return candidate;
        auto parent = dir.parent_path();
        if (parent == dir)
            break;
        dir = parent;
    }
    return {};
}
std::vector<std::size_t> animation_audio_crossings(const std::vector<AnimationAudioCue> &cues, double start,
                                                   double advance, bool loop, bool initial)
{
    std::vector<std::pair<double, std::size_t>> hits;
    if (!std::isfinite(start) || !std::isfinite(advance) || advance < 0 || advance > 1000 || start < 0 || start > 1)
        return {};
    const double end = loop ? start + advance : std::min(1.0, start + advance), minimum = std::max(start, end - 1.0);
    for (std::size_t i = 0; i < cues.size(); ++i)
    {
        const double cycle = cues[i].cycle;
        if (!std::isfinite(cycle) || cycle < 0 || cycle > 1)
            continue;
        if (initial && cycle == 0)
            hits.emplace_back(start, i);
        for (int wrap = loop ? int(std::floor(minimum)) : 0; wrap <= int(std::floor(end)); ++wrap)
        {
            const double at = wrap + cycle;
            if (at > minimum && at <= end)
                hits.emplace_back(at, i);
            if (!loop)
                break;
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [&](const auto &a, const auto &b) {
        if (a.first != b.first)
            return a.first < b.first;
        return cues[a.second].cycle > cues[b.second].cycle;
    });
    std::vector<std::size_t> result;
    for (const auto &hit : hits)
        if (result.size() < 64)
            result.push_back(hit.second);
    return result;
}
namespace
{
struct SoundChoice
{
    std::shared_ptr<AudioClip> clip;
    double weight = 0;
};
// 1 simultaneous Play layer: weighted variants plus the layer's authored linear gain.
struct SoundSet
{
    std::vector<SoundChoice> choices;
    double gain = 1;
};
struct Prepared
{
    std::map<std::string, std::vector<SoundSet>> sounds;
    std::string status;
};
}
class AnimationAudioPlayer::Impl
{
  public:
    struct Voice
    {
        std::string event;
        std::unique_ptr<AudioPlayer> player;
        float gain = 1;
    };
    std::vector<Voice> voices;
    std::mt19937 random{std::random_device{}()};
    rsr::map::Task<Prepared> task;
    std::shared_ptr<Package> bank;
    fs::path bank_path;
    std::string key, loading_key;
    Prepared ready;
    bool have_ready = false, was_playing = false;
    double expected = 0;
    ~Impl()
    {
        if (task.valid())
            task.wait();
    }
    void stop()
    {
        voices.clear();
        was_playing = false;
    }
    void stop_event(const std::string &name)
    {
        std::erase_if(voices, [&](const Voice &v) { return v.event == name; });
    }
    bool play(const std::shared_ptr<AudioClip> &clip, const std::string &name, float gain, float volume)
    {
        try
        {
            std::erase_if(voices, [](const Voice &v) { return !v.player->playing(); });
            if (voices.size() >= 32)
                voices.erase(voices.begin());
            auto voice = std::make_unique<AudioPlayer>();
            voice->volume(std::clamp(gain * volume, 0.f, 1.f));
            voice->play(*clip);
            voices.push_back({name, std::move(voice), gain});
            return true;
        }
        catch (const std::exception &e)
        {
            if (ready.status.size() < 3000)
                ready.status += std::string(e.what()) + "\n";
            return false;
        }
    }
};
AnimationAudioPlayer::AnimationAudioPlayer() : impl_(std::make_unique<Impl>()) {}
AnimationAudioPlayer::~AnimationAudioPlayer() = default;
void AnimationAudioPlayer::stop()
{
    impl_->stop();
}
void AnimationAudioPlayer::clear()
{
    auto &x = *impl_;
    x.stop();
    x.key.clear();
    x.ready = {};
    x.have_ready = false;
    x.expected = 0;
}
std::string AnimationAudioPlayer::status() const
{
    return impl_->ready.status;
}
std::size_t AnimationAudioPlayer::ready_events() const
{
    return impl_->ready.sounds.size();
}
bool AnimationAudioPlayer::prepare(std::string desired, const fs::path &path,
                                   const std::vector<AnimationAudioCue> &cues)
{
    auto &x = *impl_;
    if (desired != x.key)
    {
        x.stop();
        x.key = std::move(desired);
        x.have_ready = false;
        x.ready = {};
        x.expected = 0;
    }
    if (x.task.valid() && x.task.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
    {
        auto completed = x.task.get();
        if (x.loading_key == x.key)
        {
            x.ready = std::move(completed);
            x.have_ready = true;
        }
    }
    if (!x.have_ready && !x.task.valid())
    {
        x.loading_key = x.key;
        x.task = rsr::map::map_async([&x, path, cues] {
            Prepared result;
            try
            {
                if (path.empty())
                    throw Error("Choose the matching audio/ship/general.mbnk for animation sound");
                if (!x.bank || x.bank_path != path)
                {
                    x.bank = std::make_shared<Package>(open_audio_package(path));
                    x.bank_path = path;
                }
                std::map<std::string, const Asset *> events;
                std::map<std::uint32_t, const Asset *> sources;
                for (const auto &a : x.bank->assets)
                {
                    if (a.type == "miles_event")
                        events.emplace(lower(a.name), &a);
                    else if (a.type == "miles_source")
                        sources.emplace(std::uint32_t(a.guid), &a);
                }
                std::map<std::uint32_t, std::shared_ptr<AudioClip>> cache;
                std::size_t decoded_bytes = 0;
                for (const auto &cue : cues)
                    if (!cue.stop && !result.sounds.contains(cue.name))
                    {
                        try
                        {
                            const auto it = events.find(lower(cue.name));
                            if (it == events.end())
                                throw Error("Missing audio event: " + cue.name);
                            std::vector<SoundSet> sounds;
                            for (const auto &layer : resolve_miles_event_layers(*x.bank, *it->second))
                            {
                                SoundSet group;
                                group.gain = layer.gain;
                                for (const auto &choice : layer.choices)
                                {
                                    if (choice.first == UINT32_MAX)
                                    {
                                        group.choices.push_back({{}, choice.second});
                                        continue;
                                    }
                                    if (!cache.contains(choice.first))
                                    {
                                        const auto source = sources.find(choice.first);
                                        if (source == sources.end())
                                            throw Error("Animation audio source is absent from bank/language");
                                        auto clip =
                                            std::make_shared<AudioClip>(decode_miles_source(*x.bank, *source->second));
                                        const auto size = clip->samples.size() * sizeof(std::int16_t);
                                        if (size > 128 * 1024 * 1024 - decoded_bytes)
                                            throw Error("Sequence audio exceeds 128MiB preview cache limit");
                                        decoded_bytes += size;
                                        cache.emplace(choice.first, std::move(clip));
                                    }
                                    group.choices.push_back({cache.at(choice.first), choice.second});
                                }
                                sounds.push_back(std::move(group));
                            }
                            result.sounds.emplace(cue.name, std::move(sounds));
                        }
                        catch (const std::exception &e)
                        {
                            if (result.status.size() < 3000)
                                result.status += std::string(e.what()) + "\n";
                        }
                    }
            }
            catch (const std::exception &e)
            {
                result.status = e.what();
            }
            return result;
        });
    }
    return x.have_ready;
}
void AnimationAudioPlayer::tick(const std::vector<AnimationAudioCue> &cues, double before, double after,
                                double duration, double advance, bool playing, bool looping, float volume)
{
    auto &x = *impl_;
    volume = std::isfinite(volume) ? std::clamp(volume, 0.f, 1.f) : 0;
    for (auto &voice : x.voices)
        voice.player->volume(std::clamp(voice.gain * volume, 0.f, 1.f));
    // Until the bank is decoded nothing can sound; stay "not started" so cycle-0 cues fire once it is ready
    // (callers hold the clock at 0 while prepare() reports not ready).
    if (!x.have_ready)
    {
        x.was_playing = false;
        x.expected = after;
        return;
    }
    const bool seek = std::abs(before - x.expected) > .01;
    if (seek || (!playing && x.was_playing))
        x.voices.clear();
    if (playing && duration > 0)
    {
        const bool initial = (!x.was_playing || seek) && before == 0;
        for (auto index : animation_audio_crossings(cues, before / duration, advance / duration, looping, initial))
        {
            const auto &cue = cues[index];
            if (cue.stop)
            {
                x.stop_event(cue.name);
                continue;
            }
            const auto found = x.ready.sounds.find(cue.name);
            if (found != x.ready.sounds.end())
                for (const auto &group : found->second)
                {
                    if (group.choices.empty())
                        continue;
                    std::vector<double> weights;
                    for (const auto &choice : group.choices)
                        weights.push_back(choice.weight);
                    const auto &pcm =
                        group.choices[std::discrete_distribution<std::size_t>(weights.begin(), weights.end())(x.random)]
                            .clip;
                    if (pcm)
                        x.play(pcm, cue.name, float(group.gain), volume);
                }
        }
    }
    x.was_playing = playing && (looping || before + advance <= duration);
    x.expected = after;
}
}
