// The game's own state of an NPC next to the ladder of suspicion. The game walks and stands at ease only in its idle
// state. Its spawn scripts can mark a soldier as always alert and give him a schedule of searching for when he has
// nothing else to do. Then he searches and runs all the time, whatever he knows. The plugin takes that over at first
// sight: searching is for a soldier who suspects something, and the one who does not has the game's idle state.
#pragma once

namespace npci
{
struct GameState
{
    enum class Kind
    {
        idle,
        alert,
        other // combat, scripts and death stay the game's business
    };
    Kind kind = Kind::other;
    bool always_alert = false;
    int schedule = 0; // what he does when there is nothing else to do, 0: the game's choice
    bool enemy = false;
};

class GameStateKeeper
{
  public:
    // What has to change in the game, nothing for what stays.
    struct Change
    {
        bool drop_always_alert = false; // before the state, or the game turns idle into alert again
        bool set_schedule = false;
        int schedule = 0;
        bool to_idle = false;
        bool to_alert = false;
    };

    Change look(const GameState& now, bool relaxed)
    {
        Change out;
        const bool first = !met_;
        met_ = true;
        // Only at first sight. A map or a script that wants him alert later has its reasons.
        if (first && now.always_alert)
        {
            out.drop_always_alert = true;
            searching_ = now.schedule;
        }
        if (first || relaxed != relaxed_)
        {
            const int wanted = relaxed ? 0 : searching_;
            if (searching_ != 0 && now.schedule != wanted && (now.schedule == 0 || now.schedule == searching_))
            {
                out.set_schedule = true;
                out.schedule = wanted;
            }
            // An idle NPC the game itself woke up is left alone at first sight.
            calm_down_ = relaxed && (!first || out.drop_always_alert);
            out.to_alert = !relaxed && now.kind == GameState::Kind::idle;
        }
        relaxed_ = relaxed;
        // He may still fight or play a scene when he relaxes, so it waits for that.
        if (calm_down_ && !now.enemy && now.kind != GameState::Kind::other)
        {
            calm_down_ = false;
            out.to_idle = now.kind == GameState::Kind::alert;
        }
        return out;
    }

  private:
    bool met_ = false;
    bool relaxed_ = true;
    bool calm_down_ = false;
    int searching_ = 0; // the schedule the game gave him together with the mark
};
} // namespace npci
