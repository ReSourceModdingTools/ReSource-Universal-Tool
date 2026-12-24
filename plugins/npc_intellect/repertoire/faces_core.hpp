// Which face a soldier shows. Events of the bus begin and end rows of `faces` in repertoire.json; of the rows that
// hold for him the one with the highest priority is his face, and when a short one is over the one below shows again.
// Nothing is looked at between 2 events but the ends of rows that last a time. Engine-free.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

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

struct FaceRow
{
    std::string id;
    std::string face; // class
    double priority = 0;
    double seconds = 0; // 0: until an event of `ends`
    double fade = 0;
    double weight = 1;
    bool from_start = false; // he has it from the moment he is known, until an event ends it
    std::vector<FaceEvent> starts, ends;
};

struct FaceSettings
{
    std::string any_class;            // class of every face, whatever it shows
    std::vector<std::string> resting; // classes of faces that show nothing: another one covers them
    std::string asked_by;
    int keep_free = 0;     // layers of the engine left to its own gestures
    double again = 1;      // seconds after which a face that could not be shown, or ran out, is tried again
    double longest = 1;    // seconds a lasting face is put on for at once
    std::vector<FaceRow> rows;
};

// `classes` are those of the same file.
bool read_face_settings(const Json* object, const std::vector<ClipClass>& classes, FaceSettings& out,
                        Problems& problems);

class FaceBook
{
  public:
    using Members = std::function<std::vector<Handle>(SquadId)>;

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
    // Null: no row holds for him.
    const FaceRow* face_of(Handle npc) const;
    // When it ends by itself, infinite when it does not.
    double ends(Handle npc) const;
    void forget(Handle npc);
    void clear();

  private:
    using Held = std::map<std::size_t, double>; // row to its end
    std::size_t top(const Held& held) const;

    FaceSettings settings_;
    std::map<Handle, Held> held_;
    double next_end_ = std::numeric_limits<double>::infinity();
};

// The clip that shows a face on top of `body`, the clip his body plays (null when unknown): first the ones clips of the
// same classes play themselves. `among` is a number from 0 to 1 that decides between equal ones. Null when he has none.
const KnownClip* face_clip(const ModelRepertoire& model, std::string_view face, const KnownClip* body, double among);
// Whether a clip brings an expression of its own, more than a face at rest.
bool wears_face(const ModelRepertoire& model, const KnownClip& body, const FaceSettings& rules);
} // namespace npci
