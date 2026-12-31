// Who a soldier is: the settings of outfit.json, the draw of a role and of every trait, and what soldiers give to
// each other. Engine-free: the glue hands in facts and carries out what comes back.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"
#include "../kernel/kernel.hpp"
#include "outfit_api.hpp"

namespace npci
{
// Named yes or no facts of a soldier. One nobody could tell is not in it, and a test of it fails.
using SoldierFacts = std::map<std::string, bool, std::less<>>;
// Every name a test in outfit.json may use.
const std::vector<std::string>& soldier_fact_names();

using SoldierTests = std::vector<std::pair<std::string, bool>>;
bool holds(const SoldierTests& tests, const SoldierFacts& facts);

// A value over seniority, points in rising order with straight lines between them, and each man's own difference.
struct TraitCurve
{
    std::vector<std::pair<double, double>> points;
    double margin = 0;
    double least = 0; // the margin does not carry the value past these
    double most = 0;
};
double curve_at(const TraitCurve& curve, double seniority);
using TraitCurves = std::map<std::string, TraitCurve, std::less<>>;

struct Spread
{
    double middle = 0;
    double margin = 0;
};

enum class GiftHow : std::uint8_t
{
    add,
    scale,
    at_least
};

struct Gift
{
    std::string trait;
    double value = 0;
    GiftHow how = GiftHow::add;
};

enum class GiftSide : std::uint8_t
{
    own,
    other,
    all
};

struct Aura
{
    Gift gift;
    double radius = 0;
    GiftSide side = GiftSide::own;
    SoldierTests to;    // of who gets it
    SoldierTests while_; // of who gives it
    bool self = false;  // the giver has it too
};

struct RoleRow
{
    std::string id;
    double share = 0;               // of a squad, against the shares of the other roles that are open
    double rank_low = 0, rank_high = 0;
    SoldierTests when;              // facts of who may have it
    std::vector<std::vector<std::string>> weapons; // tried in order. Of several in 1 entry chance picks, empty: his own
    std::vector<std::string> ordnance;
    std::vector<std::string> purposes;
    std::optional<Spread> seniority; // else the common one
    TraitCurves traits;              // over the common ones
    std::map<std::string, double, std::less<>> abilities;
    std::vector<Aura> auras;
    std::vector<std::string> immune; // names of the game's damage sources that do him nothing
};

// A weapon on the back besides the one of the role. The game's own script puts the fitting one into his hands.
struct SecondWeaponRow
{
    std::string id;
    double every = 1;               // each man of this number who may have it, over all squads
    double rank_low = 0, rank_high = 0;
    SoldierTests when;
    std::vector<std::vector<std::string>> weapons; // tried in order. Of several in 1 entry chance picks
    std::vector<std::string> purposes; // what it adds. Who has them all by his role needs none
};

struct ExperienceRow
{
    std::string id;
    double from = 0; // seniority
};

struct LookRow
{
    std::string id;
    std::vector<std::string> roles;                        // empty: every role
    std::vector<std::pair<std::string, std::string>> swap; // part of the name of the model he has, model he gets
    std::vector<std::string> bodygroups;                   // chance picks 1 of their models that show something
    double empty = 0;                                      // how many get the one that shows nothing, 0 to 1
    std::vector<int> skins;                                // chance picks 1
};

// The named skins of a kind of model.
struct SkinRow
{
    std::string id;
    std::vector<std::string> models;                       // a part of the name of the model somebody has
    std::vector<std::pair<std::string, double>> shares;    // skin and how many wear it, against the other shares
    std::vector<std::pair<std::string, std::string>> swap; // as in LookRow, for whoever gets a skin his model lacks
};

// A body that says what its man is, whoever he stands with: he gets the role and keeps the body, unless it gives way.
struct BodyRow
{
    std::string id;
    std::vector<std::string> models; // a part of the name of the model somebody has. Empty: only a look, it names nobody
    std::vector<std::string> skins;  // he wears 1 of these. Empty: any
    std::string role;
    std::map<std::string, double, std::less<>> abilities; // besides those of the role
    bool gives_way = false; // to a body that joins his role, unless he was asked to keep it
    // Which men of the role can get this body when they are drawn. Without a type or names nobody gets it here.
    std::string type;                // of NPC, whose model it is
    std::vector<std::string> names;  // or the models themselves, the first the level has
    std::vector<std::string> beside; // a part of the name of the model they have, which also tells their side
    double share = 0;                // of them, against the shares of the other bodies and 1 who keep theirs
    bool replaces = false;           // nobody keeps his own while the level has this one
    double from = 0;                 // seniority. Who has it wears this and no longer those from lower on
    bool joins() const
    {
        return !type.empty() || !names.empty();
    }
};

// How somebody with the ability goes unseen from one place to the next.
struct CloakSettings
{
    std::string ability;
    double seconds = 0;
    Spread pause;      // before he does it again
    double stands = 0; // seconds he stands before it ends
};

// Something a man does to another one near him, with an end and a pause.
struct EffectRow
{
    std::string id;
    std::string ability; // of who gives it
    double radius = 0;
    double seconds = 0;
    double pause = 0;         // before the same man gives it again
    double patient_pause = 0; // before the same man gets it again
    double health_below = 0;  // share of full health of who gets it
    GiftSide side = GiftSide::own;
    SoldierTests to, while_;
    std::vector<Gift> gives;
    std::string event; // published when it starts
};

struct OutfitSettings
{
    double interval = 0; // seconds between 2 looks at who is near whom
    Spread seniority;
    double per_rank = 0; // seniority a rank adds
    std::string heal_trait;   // health per second somebody gets from others
    std::string health_trait; // more top health, as a share of his own
    TraitCurves traits;
    std::vector<RoleRow> roles;
    std::vector<SecondWeaponRow> second_weapons;
    std::vector<ExperienceRow> experience;
    std::vector<LookRow> looks;
    std::vector<SkinRow> skins;
    std::vector<BodyRow> bodies;
    CloakSettings cloak;
    std::vector<EffectRow> effects;
};

bool read_outfit_settings(std::string_view text, OutfitSettings& out, Problems& problems);

struct Recruit
{
    Handle who = kNoHandle;
    SquadId squad = kNoSquad;
    double rank = 0;
    SoldierFacts facts;
    const BodyRow* body = nullptr; // what his body says he is
    std::string model;             // the one he has of his own
    bool keeps_body = false;       // also when the row says it gives way
};

struct OtherBody
{
    const BodyRow* row = nullptr; // of the settings
    std::vector<std::string> skins; // tried in order. He needs 1 of them, empty: the first of the model
};

struct BodygroupChoice
{
    std::string group;
    double choice = 0;  // 0 to 1, which of its models that show something
    bool empty = false; // the one that shows nothing instead, a head without a helmet for one
};

struct Appearance
{
    std::vector<OtherBody> bodies; // tried in order before the swap, whose place the one he gets takes
    std::vector<std::pair<std::string, std::string>> swap;
    std::vector<BodygroupChoice> bodygroups; // each group once
    std::optional<int> skin;
    std::vector<std::string> immune;
};

// What somebody looked like before he got a model for his role. A later role starts from there again: the model of the
// first one would name a class he no longer has.
class OwnLooks
{
  public:
    struct Look
    {
        std::string model;
        std::optional<std::string> skin; // by name. None: nobody chose one for him
    };
    // now: what he looks like. It is his own unless he got its model here.
    Look of(Handle who, const Look& now) const;
    // He has another model now, which hides his own look.
    void gave(Handle who, const Look& own, const std::string& model);
    // A copy of the model he had, with other skins.
    void copied(Handle who, const std::string& from, const std::string& to);
    void forget(Handle who);
    void clear();

  private:
    struct Hidden
    {
        Look own;
        std::string given;
    };
    std::map<Handle, Hidden> hidden_;
};

// A soldier as he is now, for auras and effects.
struct Standing
{
    Handle who = kNoHandle;
    SquadId squad = kNoSquad;
    int team = 0;
    Vec3 place;
    double health_share = 1;
    SoldierFacts facts;
};

struct Started
{
    std::string effect, event;
    Handle by = kNoHandle, who = kNoHandle;
    SquadId squad = kNoSquad;
    Vec3 place;
    double seconds = 0;
};

class OutfitBook
{
  public:
    // Whether the level has loaded the weapon and its model.
    using Loaded = std::function<bool(const std::string& weapon)>;

    // What soldiers already have stays theirs.
    void configure(const OutfitSettings& settings);
    const OutfitSettings& settings() const
    {
        return settings_;
    }
    bool ready() const
    {
        return ready_;
    }

    // Draws everything about him. `out` names a second weapon only when he is to get one now. False: no role is open to him, which is final until forget(). `role` asks for that
    // one.
    bool draw(const Recruit& recruit, const Loaded& loaded, Random& chance, Outfit& out, Appearance& look,
              std::string_view role = {});
    // Whether draw() has decided about him, either way.
    bool decided(Handle who) const;
    // He got the body: he can do what its row says.
    void has_body(Handle who, const BodyRow& row);
    // He has another rank now, and the role chance gave him is not for it. draw() gives him one that is.
    bool outranks(Handle who, double rank) const;
    // The weapon could not be given to him: he has his own.
    void keeps_weapon(Handle who);
    // The second weapon is on his back now, with what it is for.
    void has_second_weapon(Handle who, const std::string& weapon);
    void forget(Handle who);
    void clear();

    // Who gives what to whom now. `all` holds the living only. Effects that begin are returned.
    std::vector<Started> pass(const std::vector<Standing>& all, double now);

    // The first row for a model, null without one. A skin from it, empty: he keeps what he has.
    const SkinRow* skins_of(std::string_view model) const;
    static std::string draw_skin(const SkinRow& row, Random& chance);
    // Whether he wears the skin of that name now.
    using Wears = std::function<bool(const std::string& skin)>;
    // The first row for a model and the skin on it, null without one.
    const BodyRow* body_of(std::string_view model, const Wears& wears) const;
    bool skin_tells(std::string_view model) const;

    // Whether somebody with the ability starts or ends to be cloaked now. moves: he is on his way somewhere. free:
    // nothing else has his body.
    enum class Cloak : std::uint8_t
    {
        stays,
        begins,
        ends
    };
    Cloak cloak(Handle who, bool moves, bool free, double now, Random& chance);

    // Until the file is read again.
    bool set_skin_share(std::string_view row, std::string_view skin, double share);

    bool of(Handle who, Outfit& out) const;
    double trait(Handle who, std::string_view name, double fallback) const;
    const double* ability(Handle who, std::string_view name) const;

  private:
    struct Man
    {
        SquadId squad = kNoSquad;
        bool dressed = false;
        bool named = false; // somebody asked for his role, or his body names it: his rank changes nothing about it
        double rank = 0;    // as he was drawn
        Outfit outfit;
        std::vector<std::string> second_purposes;
        std::map<std::string, double, std::less<>> abilities; // of his body
    };
    struct Cloaked
    {
        double until = 0;  // of the one he has
        double next = 0;   // when he may do it again
        double moved = 0;  // when he was last on his way
        bool on = false;
    };
    // The strongest of each kind.
    struct Given
    {
        std::optional<double> add, scale, at_least;
        void take(const Gift& gift);
    };
    using Gifts = std::map<std::string, Given, std::less<>>;
    struct Running
    {
        std::vector<Gift> gives;
        double until = 0;
    };

    const RoleRow* role_of(Handle who) const;
    static bool reaches(GiftSide side, int from, int to);

    OutfitSettings settings_;
    bool ready_ = false;
    double now_ = 0;
    std::map<Handle, Man> men_;
    std::map<std::string, int> since_second_; // men who could have had one since the last who got it, by row
    std::map<Handle, Gifts> gifts_;
    std::map<Handle, Cloaked> cloaks_;
    std::map<Handle, std::map<std::string, Running>> running_; // who has it, by effect
    // When an effect was last given by and to somebody.
    std::map<std::pair<Handle, std::string>, double> given_, got_;
};
} // namespace npci
