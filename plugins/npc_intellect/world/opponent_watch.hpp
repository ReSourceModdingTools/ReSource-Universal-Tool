// How an opponent uses cover, as 1 soldier sees it: which spot he stays at, when he is out of sight there, on which
// side he comes out and when the spot no longer hides him. Works on perceived positions only. Engine-free.
#pragma once

#include <map>
#include <utility>
#include <vector>

#include "../../../foundation/ai_spatial/cover.hpp"
#include "../knowledge/knowledge_api.hpp"

namespace npci
{
struct OpponentSettings
{
    float hidden_seconds = 0; // out of sight this long at a spot counts as hiding there
    float stay_seconds = 0;   // so does being seen there this long
    float steady_speed = 0;   // faster than this somebody only passes
    float forget_seconds = 0; // a spot he was not seen at for this long says nothing any more
};

enum class PeekSide : std::uint8_t
{
    none,
    left, // of the cover, looking at the wall as its user does
    right
};
const char* name_of(PeekSide side);

struct CoverUse
{
    spatial::CoverSpot spot;
    bool held = false;      // he stays there, false while he may only be passing
    bool hidden = false;    // out of the soldier's sight behind it
    bool uncovered = false; // the soldier stands where the spot does not protect against him
    PeekSide peek = PeekSide::none; // where he came out last
    double since = 0;       // game time he was first seen there
    double seen = 0;        // game time he was seen last
    float speed = 0;        // when he was seen last
};

enum class CoverChange : std::uint8_t
{
    held,
    peeked,
    uncovered,
    left
};
struct CoverNews
{
    CoverChange change = CoverChange::held;
    CoverUse use;
    bool seen = false; // false: concluded from where he went out of sight
};

class OpponentWatch
{
  public:
    using Pair = std::pair<Handle, Handle>; // the soldier, the opponent

    // `spots` are the ones known around the contact's position. Tells what is new.
    std::vector<CoverNews> note(const OpponentSettings& settings, const spatial::CoverSettings& cover,
                                const spatial::Body& body, Handle viewer, const Vec3& viewer_at,
                                const Contact& contact, const std::vector<spatial::CoverSpot>& spots, double now);
    void prune(const OpponentSettings& settings, double now);
    void forget(Handle who); // as a soldier and as an opponent
    void clear();
    const std::map<Pair, CoverUse>& uses() const;
    void set(const Pair& pair, const CoverUse& use);
    void drop_viewer(Handle viewer);

  private:
    std::map<Pair, CoverUse> uses_;
};
// The farthest from a spot that still belongs to its use: a step out and the body.
float reach_of_use(const spatial::CoverSettings& cover, const spatial::Body& body);
} // namespace npci
