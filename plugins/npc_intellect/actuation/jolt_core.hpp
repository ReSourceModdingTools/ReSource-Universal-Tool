// Which soldier's jolt starts when, and how long the player waited for it. Free of the engine. The server's thread
// and the thread that draws both use it, so it has a lock of its own. All times are seconds of one real
// clock.
#pragma once

#include "../data/settings_json.hpp"
#include "../kernel/types.hpp"

#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace npci
{
struct JoltSettings
{
    bool enabled = false;
    std::string use;
    double weight = 1;
    double fade_in_s = 0;
    double fade_out_s = 0;
    double again_share = 1; // so much of a clip has to have run before the next one takes its place
};

struct JoltClip
{
    int number = -1;
    std::string name;
    double seconds = 0;
};

struct JoltStart
{
    Handle npc = kNoHandle;
    JoltClip clip;
};

// What the player saw. Times after the hit was known on his side; below 0: it never came.
struct JoltSeen
{
    Handle npc = kNoHandle;
    std::string clip;
    double seconds = 0; // of the clip
    bool by_shot = false; // his own shot landed on his screen; otherwise the server asked for it
    double asked = 0;     // on the clock
    double moves_after = -1;
    double full_after = -1;
};

class JoltTable
{
  public:
    void set(const JoltSettings& settings);

    // The server's side.
    bool waits(Handle npc) const; // a clip is at hand
    // `open`: the shots of the player at this machine may start it.
    void offer(Handle npc, const JoltClip& clip, bool open);
    void open(Handle npc, bool on);
    void withdraw(Handle npc);
    void forget(Handle npc);
    void clear();
    double show(Handle npc, double clock);
    std::vector<Handle> known() const;
    std::vector<JoltSeen> take_seen();

    // The side that draws.
    void landed(Handle npc, double clock);
    // Once per picture. `still` says whether the body shows that clip as it was started. Returns what starts now.
    std::vector<JoltStart> picture(double clock, const std::function<bool(Handle, int)>& still);
    // It could not be started: his body is not there.
    void failed(Handle npc);

  private:
    struct Row
    {
        JoltClip next; // number below 0: none at hand
        bool open = false;
        double asked = -1;
        bool by_shot = false;
        double busy_until = -1;
        double running = 0; // seconds of the clip that runs
        // The one being measured.
        int number = -1;
        double began = 0;
        JoltSeen seen;
    };

    mutable std::mutex own_;
    JoltSettings settings_;
    std::map<Handle, Row> rows_;
    std::vector<JoltSeen> seen_;
};

// jolt.json. False when it cannot be used.
bool read_jolt_settings(std::string_view text, JoltSettings& out, Problems& problems);
} // namespace npci
