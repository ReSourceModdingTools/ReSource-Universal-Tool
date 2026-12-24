#pragma once
#include "formats/rb_audio_zones_scripts.hpp"
#include "formats/miles_event_playback.hpp"
#include <filesystem>
namespace rsr::map::audio_zones
{
// 1 room of environments.rson with everything it inherits filled in.
struct Environment
{
    using Controllers = std::vector<std::pair<std::string, double>>;
    std::string name, inherit, listener_play_event;
    bool allow_roof{true};
    std::vector<std::string> suffixes;
    // Values set on sounds playing in the room, and on the listener inside it.
    Controllers emitter, listener;
};
// Same rules as the S3 loader: the first entry is "default", others start as a copy of their inherit (or default).
std::vector<Environment> parse_environments(std::string_view text);
// Sound definitions the installed game ships. Read only.
struct Library
{
    std::filesystem::path folder;
    std::vector<Environment> environments;
    std::vector<Definition> soundscapes;
    std::vector<std::string> problems; // what is missing or unreadable, and where
    const Environment *environment(std::string_view name) const;
    const Definition *soundscape(std::string_view name) const;
};
// An empty folder means scripts/audio of the game RUT is set to.
Library read_library(std::filesystem::path folder = {});
}
namespace rsr::map
{
// polyline_segment_<n> of an emitter: "(x y z) (x y z)" from its origin. The sound sits at the point of the path
// nearest to the listener.
struct AudioSegment
{
    std::string key;
    Vec3 start{}, end{};
};
bool parse_audio_segment(std::string_view text, Vec3 &start, Vec3 &end);
std::string audio_segment_text(Vec3 start, Vec3 end);
using AudioProperties = std::vector<std::pair<std::string, std::string>>;
// Segments in number order. Keys whose text is not a segment go to `unreadable`.
std::vector<AudioSegment> audio_path(const AudioProperties &, std::vector<std::string> *unreadable = nullptr);
// The path as points when every segment starts where the one before it ends; empty otherwise.
std::vector<Vec3> audio_path_points(const std::vector<AudioSegment> &);
// Replaces the path; fewer than 2 points removes it.
void set_audio_path_points(AudioProperties &, const std::vector<Vec3> &);
}
