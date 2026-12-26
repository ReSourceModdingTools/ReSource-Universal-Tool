// The communication bus: every order, report, loss and change of mood passes through here. A message waits for its
// turn on the squad's net, is said (or shown, or passed on without a sound), reaches those who still live when it
// ends, and is acted on after each one's own delay. Engine-free: the game is behind BusWorld.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../kernel/kernel.hpp"
#include "director_core.hpp"
#include "legibility_core.hpp"
#include "tap_core.hpp"

namespace npci
{
struct CommType
{
    std::string kind;
    double priority = 0;          // the higher goes first on a net
    double expires = 0;           // seconds it may wait for its turn, 0: for ever
    std::string topic;            // kinds that mean the same share 1, so 1 of them holds the others back
    double own_seconds = 0;       // the same soldier does not say it again for so long
    double squad_seconds = 0;     // nor anybody of his squad
    double all_seconds = 0;       // nor anybody at all
    double line_seconds = -1;     // the squad does not repeat the same words for so long, below 0: as in timing
    NumberPair reaction;          // seconds from hearing it to acting on it
    double salience = 0;          // how much a player gains from knowing it, 0 to 1
    bool net = true;              // goes over the squad's net, so a tap can pass it on
    bool obeyed = false;          // somebody acts on it. It then arrives even when nothing can be said
    bool cuts_in = false;         // does not wait for the net: a warning
    bool talks_over = false;      // may begin while a mate speaks, and holds nobody back but its speaker
    bool off_net = false;         // also said by somebody who laid down his arms and left the squad's net
    std::vector<std::string> gestures; // signs, 1 of them is shown. Empty: none
    std::vector<std::string> instead; // kinds of lines that say less, the closest first
    std::vector<LineClaim> needs; // facts without which it is not said
    GivenFacts facts;             // what is true whenever somebody says it
    std::string answer;           // the kind of message an addressee answers with
    double answer_chance = 1;
    NumberPair answer_voices;     // how many of them say it aloud, the others only nod to it
    std::string no_answer;        // what the speaker says when nobody is left to answer
    std::string answers;          // the kinds another module answers with it, it waits until they are heard
};

enum class SpeakerRule
{
    source,      // an event without one is spoken of by the leader
    source_only, // nobody else can say it for him
    subject,
    leader, // of the event's squad
    witness // a living squadmate of the subject, or of the source of an event without one, the nearest
};

// Which event of the other modules leads to which message. The first row that fits is taken, unless it says `also`.
struct ListenRow
{
    std::string event; // a kind, or a prefix that ends in '.'
    std::string say;   // empty: the event's own kind
    std::string say_from; // a text of the event that names the kind, or the part of it that comes after `say`
    SpeakerRule speaker = SpeakerRule::source;
    bool to_subject = false; // else to the whole squad
    bool about_source = false; // the message is about the event's source, for somebody else who speaks of him
    bool also = false; // the rows after this one get the event too: more than 1 man has something to say
    double chance = 1;
    std::vector<LineClaim> when;
    GivenFacts facts; // what the event stands for
};

struct BusSettings
{
    bool enabled = true;
    bool mechanical_speaks = false; // whether machines have a human voice
    double heard_share = 1;    // the share of a line after which it is understood
    bool death_cuts = true;    // whoever dies stops speaking at once
    double line_seconds = 0;   // the squad does not repeat the same words for so long
    double silent_seconds = 0; // how long a message takes that makes no sound
    double gesture_seconds = 0;
    NumberPair gap;            // silence on a net between 2 messages
    NumberPair begin_gap; // seconds between the beginnings of 2 voices of a squad, also when they overlap
    NumberPair answer_gap;
    NumberPair speaker_gap; // silence of 1 soldier after his own line, before he speaks again
    std::map<std::string, CommType, std::less<>> types;
    std::vector<ListenRow> listens;
    LegibilitySettings legibility;
    TapSettings taps;
};

// The bus part of comms.json. The rest of the file belongs to the glue and is read there.
bool read_bus(const Json& document, BusSettings& out, Problems& problems);

struct Audience
{
    bool seen = false;  // a player can see him
    bool heard = false; // a player is close enough to hear him
    bool unaware = false; // none of those players knows of him
    double awareness = 0; // what the one who knows him best knows, 0 to 1
};

// What the bus asks of the game.
class BusWorld
{
  public:
    virtual bool alive(Handle who) const = 0;
    virtual std::vector<Handle> members(SquadId squad) const = 0; // living ones
    virtual SquadId squad_of(Handle who) const = 0;
    virtual Handle speaker(SpeakerRule rule, const Event& event) const = 0;
    virtual Audience audience(Handle speaker) const = 0;
    virtual bool mute(Handle speaker) const = 0;       // cannot speak at all
    // The speaker his kind of NPC names as its own, whose recordings are the only ones he may use. Empty: any voice.
    virtual std::string own_voice(Handle) const
    {
        return {};
    }
    virtual double delay_scale(Handle who) const = 0;  // 1: an average soldier
    virtual void add_facts(Event& what) const = 0;     // what the speaker knows about the subject
    virtual bool has_sound(const Take& take) const = 0;
    // `aloud`: at the speaker, for everybody near him. `radio`: the players who get the radio copy.
    virtual bool play(Handle speaker, const Take& take, bool aloud, const std::vector<Taps::Receiver>& radio) = 0;
    // Ends what play() started for him last, also the radio copies.
    virtual void stop(Handle speaker) = 0;
    // Whether 1 can hear the other without a radio.
    virtual bool in_voice_reach(Handle speaker, Handle listener) const = 0;
    // Where the speaker or his squad thinks the subject is. False when they do not know.
    virtual bool believed_place(const Event& what, Vec3& out) const = 0;

  protected:
    ~BusWorld() = default;
};

// A message on its way, for reading.
struct CommView
{
    CommId id = 0;
    std::string kind;
    Handle source = kNoHandle;
    Handle subject = kNoHandle;
    SquadId squad = kNoSquad;
    double priority = 0;
    bool said = false;  // it is being said now, else it waits for its turn
    double due = 0;     // when it may start, or when it is heard
    double expires = 0; // 0: never
};

class Bus
{
  public:
    explicit Bus(Kernel& kernel);

    void configure(BusSettings settings);
    const BusSettings& settings() const;
    // The row of a kind, or of the longest part of it that has 1: "order.flank.left", "order.flank", "order".
    const CommType* type(std::string_view kind) const;

    CommId say(BusWorld& world, const CommRequest& request, double now);
    // Turns an event of another module into a message. 0 when no row fits.
    CommId hear(BusWorld& world, const Event& event, double now);
    LineQuery query(const BusWorld& world, const Event& what) const;
    bool cancel(CommId id);
    // He laid down his arms: what he still wanted to say is dropped, he sends nothing, gets nothing, and his radio
    // lies where he stands.
    void leave_net(Handle who, const Vec3& where, double now);
    // Armed again: he picks up his radio and is on the net of his squad.
    void join_net(Handle who);
    // Something stopped him in the middle of it: messages of this kind of his end now, also the one he is saying.
    void break_off(BusWorld& world, Handle who, std::string_view kind, double now);
    void update(BusWorld& world, double now);

    bool speaking(Handle who, double now) const;
    bool net_busy(SquadId squad, double now) const;
    // When a soldier or a net is free again, 0 when it is. Setting a later time keeps it silent until then.
    double busy_until(Handle who) const;
    void set_busy_until(Handle who, double time);
    double net_free_at(SquadId squad) const;
    void set_net_free_at(SquadId squad, double time);
    // What is being said first, then what waits, in the order it came.
    std::vector<CommView> messages() const;

    // Gives him a voice unless he has 1 or is mute, and says whose he is.
    void enlist(BusWorld& world, Handle who, SquadId squad, bool leader);
    // Another list of lines. Whoever has a voice gets 1 of the new list when the list of voices is another one.
    void set_catalog(Catalog catalog);
    void merged(SquadId from, SquadId into);
    void squad_ended(SquadId squad);
    // A new level: nothing said before counts.
    void clear();
    void forget(Handle who);

    Director director;
    Legibility legibility;
    Taps taps;

  private:
    struct Message
    {
        CommId id = 0;
        CommRequest request;
        std::string type; // its row
        double priority = 0;
        double wait = 0;    // seconds it may wait for its turn, 0: for ever
        double not_before = 0;
        double expires = 0; // 0: never
        double heard_at = 0;
        bool nod = false; // an answer without a sound
    };

    static std::uint64_t net_of(const Message& message);
    // Why it is passed on without a word, nullptr when it is to be said. Silence needs no turn on the net.
    const char* silent_because(const CommType& row, const Event& what, double now) const;
    // An order must arrive: when its speaker rests for longer than it lasts he passes it on without a word.
    bool too_late_to_speak(const CommType& row, const Message& message) const;
    // Whether its speaker and the voices around him leave room for it.
    bool has_turn(const Message& message, double now) const;
    std::vector<std::string> line_kinds(const Event& what, const CommType& row) const;
    bool said_recently(const CommType& row, const Event& what, std::string_view kind, double now) const;
    bool line_recent(const Take& take, std::uint64_t key, double seconds, double now) const;
    void mark(const Event& what, std::string_view kind, double now);
    void begin(BusWorld& world, Message message, double now);
    void arrive(BusWorld& world, const Message& message, double now);
    void lose(const Message& message, const char* reason);
    // The message a reply of another module is about, 0 when that is not on its way.
    CommId answered(const CommType& row, const Event& reply) const;
    bool on_its_way(CommId id) const;
    // Somebody heard it: whoever answers may speak now, and his time to do so begins.
    void heard(const Message& message, double now);
    Event report(const char* kind, const Message& message) const;
    CommId add(BusWorld& world, CommRequest request, double now, double delay, bool nod);
    CommId tell(BusWorld& world, const ListenRow& row, const Event& event, double now);

    Kernel& kernel_;
    BusSettings settings_;
    std::vector<Message> waiting_;
    std::vector<Message> spoken_; // on their way to the addressees
    std::unordered_map<Handle, double> busy_;
    std::unordered_map<Handle, double> rests_; // until when a soldier who spoke says nothing new
    std::map<Handle, double> sounds_; // who can be heard now, and until when
    std::unordered_map<std::uint64_t, double> nets_; // when a net is free again
    std::unordered_map<std::uint64_t, double> begins_; // when the next voice of a squad may begin
    // Last time by topic: of a soldier, of a squad, of anybody (key 0).
    std::map<std::pair<std::string, std::uint64_t>, double> said_;
    std::map<std::pair<std::string, std::uint64_t>, double> lines_; // the same by the words of a line
    CommId next_ = 1;
};
} // namespace npci
