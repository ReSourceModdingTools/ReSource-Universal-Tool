#pragma once
#include "foundation/core.hpp"
#include <functional>
#include <optional>
namespace rsr
{
// What a Miles v40 event itself decides about playback. Map entities carry none of this.
struct MilesEventPlayback
{
    // Range over the Play actions the event can reach. driven = a game controller sets it while the event plays.
    struct Value
    {
        float low = 0, high = 0;
        bool driven = false, set = false;
        void add(float value);
        void add(const Value &other);
    };
    bool plays = false;       // reaches at least 1 Play action
    bool loops = false;       // a reached Play group repeats until it is stopped
    std::uint32_t repeats = 0; // most times a finite Play group plays its sample
    Value gain_db, pitch_semitones, delay_ms;
    float gain_random_db = 0, pitch_random_semitones = 0;
    std::optional<float> max_distance; // absent = the event sets no limit
    bool external = false;             // also starts an event of another bank, not included here
};
struct MilesBankPlayback
{
    std::vector<std::pair<std::string, MilesEventPlayback>> events;
    std::vector<std::string> errors;
};
// Every event of a Miles v40 bank, nested events of the same bank included. Reads the event tables only: no codec
// module, stream file or sample data is opened. An unreadable event is listed in errors and left out.
MilesBankPlayback read_miles_bank_playback(const fs::path &bank);
// 1 event action stream, already expanded. `nested` receives the names of the events it starts.
MilesEventPlayback miles_v40_playback(View actions, const std::function<std::string(std::uint32_t)> &name,
                                      std::vector<std::string> &nested);
// The LZ token stream Miles v40 events are stored in. Throws when it does not produce exactly `size` bytes.
Bytes expand_miles_v40_event(View packed, std::size_t size);
}
