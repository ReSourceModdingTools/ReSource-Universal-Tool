// Which clip is what, who may play it, what is cut or refused, the faces, and that the shipped rows leave no clip
// without a use or a recorded reason.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/repertoire/faces_core.hpp"
#include "../plugins/npc_intellect/repertoire/repertoire_core.hpp"
#include "npc_intellect_tests.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr Handle kMan = 1, kMate = 2;

constexpr const char* kRows = R"rows({
 "format": "npc-intellect-repertoire-v1",
 "scene_class": "scene",
 "reading": {"reference_activity": "ACT_IDLE", "actors": ["a", "b"], "same_length_s": 0.5, "moves_from": 8,
  "stances": [{"id": "stand", "from": 0.75}, {"id": "low", "from": -10}]},
 "choice": {"patience_s": 2, "direction_least": 0.5},
 "safety": {"margin_s": 0.1, "shortest_s": 0.5, "kills": ["KILL(now)"], "shots": ["FIRE"]},
 "shared": {"events": ["CALL(signal:skit_*)"], "names": ["*_v"]},
 "classes": [
  {"id": "scene", "any": [{"names": ["level_*"]}]},
  {"id": "dodge", "any": [{"activities": ["ACT_DODGE*"]}, {"names": ["*dodge*"]}]},
  {"id": "breach", "any": [{"names": ["breach_*"]}]},
  {"id": "face", "any": [{"names": ["*face*"]}]},
  {"id": "face_pain", "any": [{"names": ["*face_pain*"]}]},
  {"id": "face_rest", "any": [{"names": ["*face_rest*"]}]},
  {"id": "face_calm", "any": [{"names": ["*face_calm*"]}]},
  {"id": "aim", "any": [{"names": ["aim_*"]}]}],
 "uses": [
  {"id": "dodge", "classes": ["dodge"], "asked_by": "test"},
  {"id": "breach", "classes": ["breach"], "asked_by": "test", "actors": 2, "turns": true},
  {"id": "die", "classes": ["dodge"], "dying": [0]}],
 "approved_scenes": [],
 "reasons": [{"classes": ["aim"], "reason": "the game does it"}],
 "faces": {"any_class": "face", "resting": ["face_rest"], "asked_by": "faces", "again_s": 1, "look_s": 0.2, "least_s": 0.5, "wait_s": 0.5,
  "pose_least_s": 3, "pose_most_s": 7, "rows": [
  {"id": "base", "from_start": true, "face": "face_rest", "priority": 0, "seconds": 0, "fade": 0.2, "weight": 1},
  {"id": "pressed", "face": "face_pain", "priority": 1.5, "seconds": 0, "fade": 0.2, "weight": 1,
   "while": [{"value": "stress", "range": [0.5, null], "slack": 0.2}, {"value": "order", "member": "kind", "texts": ["hold"]}]},
  {"id": "calm", "from_start": true, "face": "face_calm", "priority": 1, "seconds": 0, "fade": 0.2, "weight": 1,
   "starts": [{"event": "alert", "texts": {"level": ["calm"]}}], "ends": [{"event": "alert"}]},
  {"id": "hurt", "face": "face_pain", "priority": 2, "seconds": 1, "fade": 0.2, "weight": 1,
   "starts": [{"event": "hurt", "numbers": {"share": [0.1, null]}}], "ends": []}]}
})rows";

bool load(const std::string& content, RepertoireSettings& settings, FaceSettings& faces, Problems& problems)
{
    rapidjson::Document document;
    std::string error;
    if (!parse_json(content, document, error))
    {
        problems.push_back(error);
        return false;
    }
    const bool good = read_repertoire_settings(document, settings, problems);
    return read_face_settings(member(document, "faces"), settings.classes, faces, problems) && good;
}

ClipFacts made(const std::string& name, const std::string& activity = {}, double seconds = 2, Vec3 movement = {})
{
    ClipFacts out;
    out.name = name;
    out.activity = activity;
    out.seconds = seconds;
    out.has_movement = length(movement) > 0;
    out.movement = movement;
    out.has_hip = true;
    out.hip_start = out.hip_middle = out.hip_end = 34;
    return out;
}

ClipFacts with(ClipFacts out, const std::string& event, const std::string& options, double at)
{
    out.events.push_back({event, options, at});
    return out;
}

ClipFacts layer(const std::string& name)
{
    ClipFacts out = made(name);
    out.moves_body = false;
    return out;
}

std::set<std::string> names_of(const std::vector<ClipCandidate>& from)
{
    std::set<std::string> out;
    for (const ClipCandidate& candidate : from)
        out.insert(candidate.pick.parts.front().sequence);
    return out;
}

void rule_tests()
{
    check(fits_pattern("ACT_Dodge_Left", "act_dodge*") && fits_pattern("abc", "*b*") && !fits_pattern("abc", "b*"),
          "a star stands for anything and case does not count");

    RepertoireSettings settings;
    FaceSettings faces;
    Problems problems;
    check(load(kRows, settings, faces, problems) && problems.empty(), "the rows of a repertoire are read");

    const auto model = ModelRepertoire::build(
        settings,
        {made("idle", "ACT_IDLE"), made("level_dodge", "ACT_DODGE_LEFT", 2, {0, 60, 0}),
         made("level_dodge_scene"), made("dodge_right", "", 2, {0, -60, 0}),
         with(made("dodge_late", "ACT_DODGE", 4, {0, 80, 0}), "KILL", "now", 2.1),
         with(made("dodge_early", "ACT_DODGE"), "KILL", "now", 0.2),
         with(made("dodge_other", "ACT_DODGE"), "KILL", "later", 0.2),
         with(made("dodge_fire", "ACT_DODGE"), "FIRE", "", 0),
         with(made("dodge_skit", "ACT_DODGE"), "CALL", "signal:skit_end", 1.9), made("dodge_hit_V", "ACT_DODGE"),
         with(made("breach_a", "", 7.2, {90, 0, 0}), "CALL", "signal:skit_end", 7), made("breach_b", "", 7.5), made("breach_long_a", "", 3),
         made("breach_long_b", "", 9), layer("aim_up"), layer("face_pain_1"), layer("face_calm_1")});

    check(model.find("LEVEL_DODGE")->is("dodge") && !model.find("level_dodge")->is("scene"),
          "a name is not asked about a clip whose activity says what it is");
    check(model.find("idle")->unknown && model.find("idle")->is("scene"), "a clip no row knows counts as a scene");
    check(model.find("dodge_right")->by_name, "a clip that says nothing about itself is known by its name");

    {
        ClipAsk alone;
        alone.use = "dodge";
        AskState state;
        state.own = &model;
        std::string why;
        const std::set<std::string> found = names_of(candidates(settings, alone, state, why));
        check(found.count("dodge_other") && !found.count("dodge_skit") && !found.count("dodge_hit_V"),
              "nobody plays his part of an act of 2 alone");
    }
    ClipAsk ask;
    ask.use = "dodge";
    ask.npc = kMan;
    AskState state;
    state.own = &model;
    std::string why;
    auto found = candidates(settings, ask, state, why);
    check(names_of(found) == std::set<std::string>{"level_dodge", "dodge_right", "dodge_late", "dodge_other"},
          "scenes, early deaths and unwanted shots are kept out");
    const auto late = std::find_if(found.begin(), found.end(), [](const ClipCandidate& candidate) {
        return candidate.pick.parts.front().sequence == "dodge_late";
    });
    check(late != found.end() && std::abs(late->pick.seconds - 2.0) < 1e-6 &&
              std::abs(late->pick.parts.front().until_s - 2.0) < 1e-6 && std::abs(late->pick.ends_at.y - 40) < 1e-3,
          "a clip that kills late is cut before it, and so is its way");

    ask.has_toward = true;
    ask.toward = {0, -1, 0};
    found = candidates(settings, ask, state, why);
    check(!names_of(found).contains("level_dodge") && names_of(found).contains("dodge_right"),
          "a clip that moves the wrong way is kept out");
    ask.has_toward = false;

    ask.use = "die";
    check(names_of(candidates(settings, ask, state, why)).contains("dodge_early"), "who has to die may be killed");

    ask.use = "breach";
    check(candidates(settings, ask, state, why).empty() && !why.empty(), "an act for 2 is not played by 1");
    ask.partners = {kMate};
    state.partners = {&model};
    ask.has_toward = true;
    found = candidates(settings, ask, state, why);
    check(found.size() == 1 && found.front().pick.parts.size() == 2 &&
              found.front().pick.parts[0].sequence == "breach_a" && found.front().pick.parts[1].npc == kMate &&
              found.front().pick.parts[1].sequence == "breach_b",
          "both parts of an act of about the same length are handed out");
    check(found.size() == 1 && std::abs(found.front().pick.ends_at.y + 90) < 1e-3,
          "a use that turns him sends the clip the way he wants to go");

    ClipPick pick;
    check(!draw(found, [] { return 0.0; }, [](const ClipPick&) { return false; }, pick, why) && !why.empty(),
          "a clip that ends nowhere he can stand is not played");

    ShownClips shown;
    std::vector<ClipCandidate> three;
    for (const char* const clip : {"a", "b", "c"})
    {
        ClipCandidate one;
        one.worth = 1;
        one.pick.parts.emplace_back().sequence = clip;
        three.push_back(one);
    }
    std::vector<std::string> order;
    for (int i = 0; i < 9; ++i)
        for (const std::vector<ClipCandidate>& equal : by_novelty(three, shown))
            if (!equal.empty())
            {
                order.push_back(equal.back().pick.parts.front().sequence);
                note_shown(shown, order.back());
                break;
            }
    bool every = order.size() == 9;
    for (std::size_t i = 0; every && i < 9; i += 3)
        every = order[i] != order[i + 1] && order[i + 1] != order[i + 2] && order[i] != order[i + 2] &&
                (i == 0 || order[i] != order[i - 1]);
    check(every, "a varied use shows every clip once before any comes again");

    settings.approved_scenes.push_back({"level_dodge_scene", "dodge", 1});
    ask = {};
    ask.use = "dodge";
    ask.npc = kMan;
    check(names_of(candidates(settings, ask, state, why)).contains("level_dodge_scene"),
          "a row of approved_scenes is all a scene needs");

    std::map<std::string, CoverageRow> rows;
    for (CoverageRow& row : coverage(settings, model, {{"face_pain", "faces"}}))
        rows.emplace(row.clip, std::move(row));
    check(rows.at("breach_b").asked_by.size() == 1 && rows.at("face_pain_1").reason.empty(),
          "the second part of an act and a face count as reached");
    check(rows.at("aim_up").recorded && !rows.at("breach_long_a").recorded && !rows.at("idle").recorded,
          "what nobody gets and nobody gave a reason for is told apart");

    std::string bad = kRows;
    bad.replace(bad.find("\"classes\": [\"breach\"]"), 21, "\"classes\": [\"scenes\"]");
    problems.clear();
    check(!load(bad, settings, faces, problems) && !problems.empty(), "a use of a class without a row is refused");
}

void face_tests()
{
    RepertoireSettings settings;
    FaceSettings rows;
    Problems problems;
    check(load(kRows, settings, rows, problems), "the face rows are read");
    FaceBook book;
    book.configure(rows);
    const FaceBook::Members none = [](SquadId) { return std::vector<Handle>{}; };
    const auto send = [&](const char* kind, const char* level, double share, double now) {
        Event event;
        event.kind = kind;
        event.source = kMan;
        if (*level)
            event.set("level", std::string_view(level));
        event.set("share", share);
        return book.event(event, none, now);
    };
    check(send("alert", "calm", 0, 0).size() == 1 && book.face_of(kMan) && book.face_of(kMan)->id == "calm",
          "an event begins a face");
    check(send("hurt", "", 0.05, 1).empty(), "a number out of its range begins nothing");
    check(send("hurt", "", 0.5, 1).size() == 1 && book.face_of(kMan)->id == "hurt", "the higher priority shows");
    check(book.expire(1.5).empty() && book.expire(2.1).size() == 1 && book.face_of(kMan)->id == "calm",
          "when a short face is over the one below shows again");
    check(send("alert", "combat", 0, 3).size() == 1 && book.face_of(kMan) && book.face_of(kMan)->id == "base",
          "an event ends a face, and the one that holds always is there");

    double stress = 0.4;
    const auto read = [&](const std::string& name, Value& out) {
        if (name == "stress")
            out = Value::num(stress);
        else
            out = Value::object().set("kind", Value::str("hold"));
        return name == "stress" || name == "order";
    };
    check(!book.look(kMan, read) && book.face_of(kMan)->id == "base", "a value below its range begins no face");
    stress = 0.6;
    check(book.look(kMan, read) && book.face_of(kMan)->id == "pressed", "values begin a face");
    stress = 0.35;
    check(!book.look(kMan, read) && book.face_of(kMan)->id == "pressed", "a small swing does not end it");
    book.configure(rows);
    check(book.face_of(kMan) && book.face_of(kMan)->id == "pressed", "settings read again keep the rows that hold");
    stress = 0.2;
    check(book.look(kMan, read) && book.face_of(kMan)->id == "base", "a large one does");
    check(!book.look(kMan, [](const std::string&, Value&) { return false; }), "a value nobody can tell holds nothing");
    std::string endless = kRows;
    endless.replace(endless.find("\"from_start\": true, \"face\": \"face_rest\""), 18, "\"from_start\": false");
    RepertoireSettings other;
    FaceSettings refused;
    check(!load(endless, other, refused, problems), "without a row that holds always the faces are refused");

    ClipFacts body = made("idle", "ACT_IDLE");
    body.layers = {"face_calm_2"};
    const auto model = ModelRepertoire::build(
        settings, {body, made("dodge_1"), layer("face_calm_1"), layer("face_calm_2"), layer("face_pain_1")});
    const KnownClip* const idle = model.find("idle");
    check(wears_face(model, *idle, rows) && !wears_face(model, *model.find("dodge_1"), rows),
          "a clip that brings its own face is known");
    ClipFacts rest = made("rest", "ACT_IDLE");
    rest.layers = {"face_rest_1"};
    const auto resting = ModelRepertoire::build(settings, {rest, layer("face_rest_1")});
    check(!wears_face(resting, *resting.find("rest"), rows), "a face at rest is no expression, so another covers it");
    FaceBook fresh;
    fresh.configure(rows);
    check(fresh.begin(kMan) && fresh.face_of(kMan) && fresh.face_of(kMan)->id == "calm" && !fresh.begin(kMan),
          "a man nothing happened to has the face he starts with");
    const KnownClip* const worn = face_clip(model, "face_calm", idle, false, "", 0);
    check(worn && worn->facts.name == "face_calm_2", "a face made for such clips is taken first");
    check(!face_clip(model, "aim", idle, false, "", 0), "a model without the face shows none");
    ClipFacts over = layer("face_pain_over"), added = layer("face_pain_add");
    over.additive = false;
    over.moves_body = false;
    added.additive = true;
    over.seconds = 2;
    const auto both = ModelRepertoire::build(settings, {added, over});
    const auto is = [](const KnownClip* clip, const char* name) { return clip && clip->facts.name == name; };
    check(is(face_clip(both, "face_pain", nullptr, true, "", 0), "face_pain_over") &&
              is(face_clip(both, "face_pain", nullptr, true, "face_pain_over", 0.99), "face_pain_over"),
          "a body clip with an expression of its own is covered, not doubled");
    check(is(face_clip(both, "face_pain", nullptr, false, "face_pain_add", 0), "face_pain_over") &&
              is(face_clip(both, "face_pain", nullptr, false, "face_pain_over", 0), "face_pain_add"),
          "the next face of a kind is another one");
    check(face_seconds(*both.find("face_pain_over"), 0.2, rows, 0) == 1.8, "a moving face is followed before its end");
    check(face_seconds(*both.find("face_pain_over"), 2, rows, 0) == 3 &&
              face_seconds(*both.find("face_pain_over"), 2, rows, 1) == 7,
          "a single pose is held as the settings say");
}

// ---- the shipped rows against a table of all clips, which is not part of the repository

std::vector<std::string> split(const std::string& line, char at)
{
    std::vector<std::string> out;
    std::stringstream in(line);
    for (std::string cell; std::getline(in, cell, at);)
        out.push_back(cell);
    return out;
}

std::string setting_of_system(const char* name)
{
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value)
        return {};
    std::string out(value);
    std::free(value);
    return out;
}

// NAME@seconds(options)
ClipEvent event_of(const std::string& cell)
{
    ClipEvent out;
    const std::size_t at = cell.find('@'), open = cell.find('(', at == std::string::npos ? 0 : at);
    out.name = cell.substr(0, at);
    if (at != std::string::npos)
        out.at = std::atof(cell.c_str() + at + 1);
    if (open != std::string::npos)
        out.options = cell.substr(open + 1, cell.rfind(')') - open - 1);
    return out;
}

std::vector<ClipFacts> table(const std::string& path)
{
    std::vector<ClipFacts> out;
    std::ifstream in(path);
    std::string line;
    if (!std::getline(in, line))
        return out;
    std::map<std::string, std::size_t> columns;
    for (const std::string& name : split(line, '\t'))
        columns.emplace(name, columns.size());
    std::set<std::string> known;
    while (std::getline(in, line))
    {
        const std::vector<std::string> cells = split(line, '\t');
        const auto cell = [&](const char* name) {
            const auto column = columns.find(name);
            return column == columns.end() || column->second >= cells.size() ? std::string() : cells[column->second];
        };
        const auto number = [&](const char* name) { return std::atof(cell(name).c_str()); };
        const auto weight = [&](const char* name) { return cell(name).empty() ? 1.0 : number(name); };
        // The model with every clip of the soldiers.
        if (cell("models").find("soldier-all") == std::string::npos || !known.insert(cell("sequence")).second)
            continue;
        ClipFacts clip;
        clip.name = cell("sequence");
        clip.activity = cell("activity");
        clip.seconds = number("seconds");
        clip.loop = cell("loop") == "1";
        clip.additive = cell("delta") == "1";
        clip.moves_body = weight("leg_weight") != 0 || weight("spine_weight") != 0;
        clip.has_movement = cell("movement") == "yes";
        clip.movement = {static_cast<float>(number("dx")), static_cast<float>(number("dy")),
                         static_cast<float>(number("dz"))};
        clip.turn = number("dyaw");
        for (const std::string& event : split(cell("events"), ';'))
            clip.events.push_back(event_of(event));
        out.push_back(std::move(clip));
    }
    return out;
}

void shipped_tests()
{
    std::string content;
    RepertoireSettings settings;
    FaceSettings rows;
    Problems problems;
    const bool good = read_file(npci_tests::profile_folder() / "repertoire.json", content) &&
                      load(content, settings, rows, problems);
    for (const std::string& problem : problems)
        std::printf("  %s\n", problem.c_str());
    check(good && problems.empty(), "the shipped repertoire.json is read without a remark");
    for (const FaceRow& row : rows.rows)
        check(row.always() || !row.states.empty() || (!row.starts.empty() && (row.seconds > 0 || !row.ends.empty())),
              "every face begins somewhere and ends again");
    FaceBook book;
    book.configure(rows);
    const auto squad = [](SquadId) { return std::vector<Handle>{kMan, kMan + 1}; };
    const auto wears = [&](Handle who, const char* id) { return book.face_of(who) && book.face_of(who)->id == id; };
    book.begin(kMan);
    book.begin(kMan + 1);
    check(wears(kMan, "calm") && wears(kMan + 1, "calm"), "every soldier has a face before anything happened");
    Event said;
    said.kind = "remains.added";
    said.squad = 1;
    said.subject = kMan + 2;
    book.event(said, squad, 0);
    check(wears(kMan, "shocked") && wears(kMan + 1, "shocked"), "a death shocks the whole squad");
    book.expire(2);
    check(wears(kMan, "grieving"), "grief follows the shock");
    book.expire(10);
    check(wears(kMan, "calm"), "then his lasting face is back");
    {
        std::map<std::string, Value> now{{"knowledge.alert", Value::str("combat")}, {"squad.rank", Value::num(0)}};
        const auto look = [&] {
            book.look(kMan, [&](const std::string& name, Value& out) {
                const auto at = now.find(name);
                return at != now.end() && (out = at->second, true);
            });
        };
        look();
        check(wears(kMan, "fighting"), "a fighting man looks like one");
        now["squad.rank"] = Value::num(1);
        look();
        check(wears(kMan, "fighting_veteran"), "an old hand looks another way");
        now["actuation.stress"] = Value::num(0.5);
        look();
        check(wears(kMan, "under_fire"), "fire close by shows");
        now["member.order"] = Value::object().set("kind", Value::str("withdraw"));
        look();
        check(wears(kMan, "falling_back"), "falling back shows");
        now["actuation.stress"] = Value::num(0.9);
        look();
        check(wears(kMan, "suppressed"), "more fire than he can take shows");
        now["actuation.stress"] = Value::num(0.7);
        look();
        check(wears(kMan, "suppressed"), "and stays over a small swing");
        now = {{"knowledge.alert", Value::str("relaxed")}};
        look();
        check(wears(kMan, "relaxed"), "calm again, it is all gone");
    }
    check(settings.approved_scenes.empty(), "no scene is approved until somebody does");
    {
        const auto arc = ModelRepertoire::build(settings,
            {made("pt_arc_mine_activate", "", 25.7), made("pt_arc_mine_activate_idle", "", 14.3),
             made("pt_react_ARC_slowfall", "", 5.8), made("pt_agent_react_ARC_scream", "ACT_STUNNED", 4.2)});
        check(arc.find("pt_arc_mine_activate")->is("scene") && !arc.find("pt_arc_mine_activate")->is("stun") &&
                  arc.find("pt_arc_mine_activate_idle")->is("scene"),
              "setting up an arc mine is a scene, not a stun");
        check(arc.find("pt_react_ARC_slowfall")->is("stun") && arc.find("pt_agent_react_ARC_scream")->is("stun"),
              "a man shaken by an arc blast is stunned, with or without an activity");
    }

    const std::string path = setting_of_system("NPCI_CLIP_TABLE");
    if (path.empty())
    {
        std::printf("  NPCI_CLIP_TABLE names no table of clips, so the coverage is not counted\n");
        return;
    }
    const auto model = ModelRepertoire::build(settings, table(path));
    std::map<std::string, std::string> also;
    for (const FaceRow& row : rows.rows)
        also.emplace(row.face, rows.asked_by);
    std::size_t asked = 0, unasked = 0, recorded = 0, scenes = 0, unknown = 0, left = 0;
    for (const CoverageRow& row : coverage(settings, model, also))
        if (!row.asked_by.empty())
            ++asked;
        else if (row.scene)
            ++(row.recorded ? scenes : unknown);
        else if (!row.uses.empty())
            ++unasked;
        else if (row.recorded)
            ++recorded;
        else if (++left)
            std::printf("  %s: %s\n", row.clip.c_str(), row.reason.c_str());
    std::printf("  %zu clips: %zu asked for, %zu in a use nobody asks for, %zu with a reason, %zu scenes, "
                "%zu no row knows\n",
                model.clips().size(), asked, unasked, recorded, scenes, unknown);
    check(!model.clips().empty() && left == 0, "every clip but the scenes has a use or a recorded reason");
}

const npci_tests::Suite suite("repertoire", [] {
    rule_tests();
    face_tests();
    shipped_tests();
});
} // namespace
