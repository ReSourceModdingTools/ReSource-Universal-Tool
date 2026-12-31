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
    bool ordered = false; // on his way to a place a script or the game sent him to
};

class GameStateKeeper
{
  public:
    // What has to change in the game, nothing for what stays.
    struct Change
    {
        bool drop_always_alert = false; // before the state, or the game turns idle into alert again
        bool give_always_alert = false; // the mark his spawn script gave him, for the time of its order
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
            marked_ = true;
            searching_ = now.schedule;
        }
        // The game walks an idle NPC to the place a script sends him to and runs every other one there. The script
        // gave its order to the soldier it had spawned: with the mark he runs there as he does without the plugin,
        // and the one it spawned at ease walks. The mark is his again until he is there.
        bool back = false;
        if (marked_ && now.ordered != on_order_)
        {
            on_order_ = now.ordered;
            out.drop_always_alert = !on_order_ && now.always_alert;
            out.give_always_alert = on_order_ && !now.always_alert;
            out.to_alert = on_order_ && now.kind == GameState::Kind::idle;
            back = !on_order_;
        }
        if (on_order_)
        {
            relaxed_ = relaxed;
            return out;
        }
        if (first || back || relaxed != relaxed_)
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
    bool marked_ = false;   // his spawn script had marked him as always alert
    bool on_order_ = false; // he carries out an order of a script or the game
    bool relaxed_ = true;
    bool calm_down_ = false;
    int searching_ = 0; // the schedule the game gave him together with the mark
};
} // namespace npci
