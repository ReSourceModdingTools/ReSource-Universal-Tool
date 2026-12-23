#include "formats/imgui_audio.hpp"
#include <imgui.h>
#include <cmath>
#include "engine/gui_actions.hpp"
#include "foundation/keybindings.hpp"
namespace rsr
{
void ImGuiAudioPanel::reset()
{
    selected_ = nullptr;
    meter_.Reset();
    level_db_ = peak_db_ = -60;
    peak_hold_ = clip_hold_ = 0;
    previous_position_ = 0;
}
void ImGuiAudioPanel::level(const AudioClip &clip, AudioPlayer &player, bool reset_meter)
{
    if (reset_meter)
    {
        meter_.Reset();
        level_db_ = peak_db_ = -60;
        peak_hold_ = clip_hold_ = 0;
    }
    const auto position = player.position();
    if (player.playing() && clip.channels && clip.sample_rate)
    {
        // Meter the decoded PCM immediately preceding the current output cursor.
        // No full-clip scan, allocation, new decoder or audio callback lock.
        const auto frames = clip.samples.size() / clip.channels;
        const auto end = std::min(frames, std::size_t(std::max(0.0, position) * clip.sample_rate));
        const auto window = std::size_t(std::clamp(double(ImGui::GetIO().DeltaTime), .001, .05) * clip.sample_rate);
        const auto begin = end > window ? end - window : 0;
        if (end > begin)
            meter_.Process(clip.samples.data() + begin * clip.channels, (end - begin) * clip.channels,
                           (end - begin) * clip.channels, false, player.volume());
        else
            meter_.Reset();
    }
    else
        meter_.Reset();
    previous_position_ = position;
    const auto reading = meter_.Consume();
    const float dt = std::max(0.f, ImGui::GetIO().DeltaTime);
    const auto decibels = [](float value) {
        return value > 0 ? std::max(-60.f, 20.f * std::log10(value)) : -60.f;
    };
    const float target = decibels(reading.rms);
    level_db_ = std::max(target, level_db_ - 24.0f * dt);
    peak_hold_ = std::max(0.0f, peak_hold_ - dt);
    if (peak_hold_ == 0)
        peak_db_ = std::max(-60.0f, peak_db_ - 24.0f * dt);
    if (reading.peak > 0 && decibels(reading.peak) >= peak_db_)
    {
        peak_db_ = decibels(reading.peak);
        peak_hold_ = 0.6f;
    }
    clip_hold_ = reading.clipping ? 0.8f : std::max(0.0f, clip_hold_ - dt);

    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 size(200.0f, 14.0f);
    ImGui::InvisibleButton("##AudioLevelMeter", size);
    const bool hovered = ImGui::IsItemHovered();
    auto draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(origin, ImVec2(origin.x + size.x, origin.y + size.y), ImGui::GetColorU32(ImGuiCol_FrameBg),
                        2.0f);
    const float fraction = std::clamp((level_db_ + 60.0f) / 60.0f, 0.0f, 1.0f);
    for (int i = 0; i < 40; ++i)
    {
        const float start = i / 40.0f;
        if (start >= fraction)
            break;
        const float end = std::min((i + 1) / 40.0f, fraction);
        // Green -> yellow -> orange. Red is reserved for full-scale/clip indication.
        const ImVec4 color = start < 0.8f ? ImVec4(0.2f + 0.8f * (start / 0.8f), 0.8f, 0.1f, 1.0f)
                                          : ImVec4(1.0f, 0.8f - 0.4f * ((start - 0.8f) / 0.2f), 0.05f, 1.0f);
        draw->AddRectFilled(ImVec2(origin.x + size.x * start, origin.y),
                            ImVec2(origin.x + size.x * end, origin.y + size.y), ImGui::GetColorU32(color));
    }
    const float peakX = origin.x + size.x * std::clamp((peak_db_ + 60.0f) / 60.0f, 0.0f, 1.0f);
    if (peak_db_ > -60.0f)
        draw->AddLine(ImVec2(peakX, origin.y), ImVec2(peakX, origin.y + size.y), IM_COL32(255, 255, 255, 255), 2.0f);
    if (clip_hold_ > 0)
        draw->AddRectFilled(ImVec2(origin.x + size.x - 6, origin.y), ImVec2(origin.x + size.x, origin.y + size.y),
                            IM_COL32(255, 35, 35, 255));
    ImGui::SameLine();
    if (clip_hold_ > 0)
        ImGui::TextColored(ImVec4(1, 0.15f, 0.15f, 1), "CLIP");
    else
        ImGui::TextUnformatted("Level");
    if (level_db_ <= -60.0f && peak_db_ <= -60.0f)
        ImGui::TextUnformatted("RMS: -inf | Peak: -inf dBFS");
    else
        ImGui::Text("RMS: %.1f | Peak: %.1f dBFS", level_db_, peak_db_);
    if (hovered)
        ImGui::SetTooltip(
            "Decoded PCM at the output cursor, after preview volume; RMS across channels and peak across any channel.\nRed: digital full scale / possible clipping (0.8 s hold).\nScale: -60 to 0 dBFS. Not LUFS or system-output loudness.");
}

void ImGuiAudioPanel::draw(const AudioClip &clip, AudioPlayer &player, bool focused)
{
    const bool changed = selected_ != &clip;
    if (changed)
    {
        selected_ = &clip;
        previous_position_ = 0;
        player.play(clip);
    }
    ImGui::Text("%u Hz | %u channels | %.3f seconds", clip.sample_rate, clip.channels, clip.duration());
    const auto &io = ImGui::GetIO();
    bool toggle = focused && !io.WantTextInput && !ImGui::IsAnyItemActive() && rsr::keys::pressed("audio.play_pause");
    toggle |= rsr::aligned_button(player.playing() ? "Pause" : "Play", {90, 32});
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Play / pause (Space). Finished sounds restart.");
    if (toggle)
    {
        if (player.playing())
            player.pause();
        else if (player.paused())
            player.resume();
        else
            player.play(clip);
    }
    ImGui::SameLine();
    if (rsr::aligned_button("Stop", {90, 32}))
        player.stop();
    if (player.looping() && player.finished() && !player.paused())
        player.play(clip);
    float position = float(player.position()), duration = float(clip.duration());
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##AudioTimeline", &position, 0, duration, "%.3f s", ImGuiSliderFlags_AlwaysClamp))
    {
        const bool stay_paused = !player.playing();
        if (player.finished() || player.position() == 0)
        {
            player.play(clip);
            if (stay_paused)
                player.pause();
        }
        player.seek(position);
    }
    ImGui::TextDisabled("%.3f / %.3f s", player.position(), clip.duration());
    float volume = player.volume() * 100.f;
    ImGui::SetNextItemWidth(200);
    if (ImGui::SliderFloat("Volume##AudioPreview", &volume, 0, 100, "%.0f%%", ImGuiSliderFlags_AlwaysClamp))
        player.volume(volume / 100.f);
    bool loop = player.looping();
    if (ImGui::Checkbox("Loop##AudioPreview", &loop))
        player.looping(loop);
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Repeat the entire sound. Retained for this session; game loop markers are not used.");
    level(clip, player, changed);
    for (const auto &warning : clip.warnings)
        ImGui::TextWrapped("%s", warning.c_str());
}
}
