// Which face a soldier shows. Events of the bus begin and end rows of `faces` in repertoire.json; of the rows that
// hold for him the one with the highest priority is his face, and when a short one is over the one below shows again.
// Other rows hold while values of his, any the registry has, are as the row wants them. 1 row holds always, so nobody is
// ever without a face. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "../kernel/registry.hpp"
#include "repertoire_core.hpp"

namespace npci
{
enum class FaceOf
{
    source,
    subject,
    squad // every man of the squad
};

struct FaceEvent
{
    std::string kind; // ends in '.' for every kind that begins so
    FaceOf who = FaceOf::source;
    std::vector<std::pair<std::string, Range>> numbers;
    std::vector<std::pair<std::string, std::vector<std::string>>> texts;

    bool fits(const Event& event) const;
};

// A value the registry has of him.
struct FaceState
{
    std::string value;  // name of the property
    std::string member; // of it, when it is a table
    Range range;        // of a number
    double slack = 0;   // so much further the number may go before a row that holds ends
    std::vector<std::string> texts;
    std::optional<bool> is;

    bool holds(const Value& read, bool held) const;
};

struct FaceRow
{
    std::string id;
    std::string face; // class
    double priority = 0;
    double seconds = 0; // 0: until an event of `ends`
    double fade = 0;
    double weight = 1;
    double wait = -1; // seconds it waits for a free layer to fade in on, below 0: as the settings say
    bool from_start = false; // he has it from the moment he is known, until an event ends it
    std::vector<FaceEvent> starts, ends;
    std::vector<FaceState> states; // it holds while all of them do

    bool always() const
    {
        return from_start && ends.empty() && seconds <= 0;
    }
};

struct FaceSettings
{
    std::string any_class;            // class of every face, whatever it shows
    std::vector<std::string> resting; // classes of faces that show nothing: another one covers them
    std::string asked_by;
    double again = 1; // seconds after which the same row, begun again, shows again
    double look = 1;  // seconds between 2 looks at the values of a man
    double least = 0; // seconds a face stays before one of less priority follows
    double wait = 0;  // seconds a new face waits for a free layer to fade in on, before it replaces the old one at once
    double pose_least = 1, pose_most = 1; // seconds a clip of a single pose is held before another of its class
    std::vector<FaceRow> rows;
};

// `classes` are those of the same file.
bool read_face_settings(const Json* object, const std::vector<ClipClass>& classes, FaceSettings& out,
                        Problems& problems);

class FaceBook
{
  public:
    using Members = std::function<std::vector<Handle>(SquadId)>;
    // False: nobody can tell the value now, so rows that want it do not hold.
    using Read = std::function<bool(const std::string& name, Value& out)>;

    // Rows that hold go on when the new settings have one of the same name.
    void configure(FaceSettings settings);
    const FaceSettings& settings() const
    {
        return settings_;
    }
    // Every event kind a row waits for.
    std::vector<std::string> kinds() const;
    // Gives a man nothing is known of the rows he starts with. False when he has some already, or there are none.
    bool begin(Handle npc);
    // The soldiers whose face is another now. An event ends rows before it begins some.
    std::vector<Handle> event(const Event& event, const Members& members, double now);
    // The same for rows whose time is over.
    std::vector<Handle> expire(double now);
    // Looks at the values the rows want. True when his face is another now.
    bool look(Handle npc, const Read& read);
    // Null: nothing is known of him.
    const FaceRow* face_of(Handle npc) const;
    // Every row that holds for him, the highest priority first.
    std::vector<const FaceRow*> faces_of(Handle npc) const;
    // When it ends by itself, infinite when it does not.
    double ends(Handle npc) const;
    void forget(Handle npc);
    void clear();

  private:
    using Held = std::map<std::size_t, double>; // row to its end
    std::size_t top(const Held& held) const;
    Held& begun(Handle npc);

    FaceSettings settings_;
    std::map<Handle, Held> held_;
    double next_end_ = std::numeric_limits<double>::infinity();
};

// The clip that shows a face on top of `body`, the clip his body plays (null when unknown): first the ones clips of the
// same classes play themselves. A body clip with an expression of its own is covered by a face that replaces it where
// the model has one, as one that is added would double it. `last` is the clip he wore, another one is taken when there is
// one. `among` is a number from 0 to 1 that decides between equal ones. Null when he has none.
const KnownClip* face_clip(const ModelRepertoire& model, std::string_view face, const KnownClip* body, bool cover,
                           std::string_view last, double among);
// The seconds a clip is shown before the next of its class: a moving one to its end, a pose as the settings say.
double face_seconds(const KnownClip& clip, double fade, const FaceSettings& rules, double among);
// Whether a clip brings an expression of its own, more than a face at rest.
bool wears_face(const ModelRepertoire& model, const KnownClip& body, const FaceSettings& rules);
} // namespace npci
