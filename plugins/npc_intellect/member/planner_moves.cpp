#include "planner_moves.hpp"

#include <algorithm>
#include <cmath>
#include <initializer_list>

#include "../actuation/number_fields.hpp"

namespace npci
{

bool agrees(Wanted wanted, bool is)
{
    return wanted == Wanted::any || (wanted == Wanted::yes) == is;
}
namespace
{
constexpr double kDegrees = 57.29577951308232; // of 1 radian

const Json* list_of(const Json& object, const char* name, const std::string& where, Problems& problems)
{
    const auto found = object.FindMember(name);
    if (found != object.MemberEnd() && found->value.IsArray())
        return &found->value;
    problems.push_back(where + ": \"" + name + "\" is not a list");
    return nullptr;
}

const Json* table_of(const Json& object, const char* name, Problems& problems)
{
    const auto found = object.FindMember(name);
    if (found != object.MemberEnd() && found->value.IsObject())
        return &found->value;
    problems.push_back(std::string("member: \"") + name + "\" is not a table");
    return nullptr;
}

bool read_text(const Json& row, const char* name, std::string& out, const std::string& where, Problems& problems)
{
    if (text(row, name, out))
        return true;
    problems.push_back(where + ": \"" + name + "\" is no text");
    return false;
}

bool read_flag(const Json& row, const char* name, bool& out, const std::string& where, Problems& problems)
{
    if (flag(row, name, out))
        return true;
    problems.push_back(where + ": \"" + name + "\" is not true or false");
    return false;
}

bool read_texts(const Json& row, const char* name, std::vector<std::string>& out, const std::string& where,
                Problems& problems)
{
    const Json* const list = list_of(row, name, where, problems);
    if (!list)
        return false;
    for (const Json& item : list->GetArray())
    {
        if (!item.IsString())
        {
            problems.push_back(where + ": \"" + name + "\" holds something that is no text");
            return false;
        }
        out.emplace_back(item.GetString(), item.GetStringLength());
    }
    return true;
}

bool read_curve(const Json& row, const char* name, Curve& out, const std::string& where, Problems& problems)
{
    const Json* const list = list_of(row, name, where, problems);
    if (!list)
        return false;
    for (const Json& point : list->GetArray())
    {
        const bool good = point.IsArray() && point.Size() == 2 && point[0].IsNumber() && point[1].IsNumber() &&
                          (out.empty() || point[0].GetDouble() > out.back().first);
        if (!good)
        {
            problems.push_back(where + ": \"" + name + "\" needs points [trait, value] in rising order");
            return false;
        }
        out.emplace_back(point[0].GetDouble(), point[1].GetDouble());
    }
    if (out.empty())
        problems.push_back(where + ": \"" + name + "\" has no point");
    return !out.empty();
}

// Each is {"use": name}, {"activity": name} or {"sequence": name}, with "at_s" where a moment of it matters and
// "until_s" where it has to end early.
bool read_clips(const Json& row, const char* name, std::vector<MoveClip>& out, const std::string& where,
                Problems& problems, bool timed = false, bool holds = false)
{
    const Json* const list = list_of(row, name, where, problems);
    if (!list)
        return false;
    for (const Json& item : list->GetArray())
    {
        MoveClip clip;
        clip.holds = holds;
        for (const auto& [key, kind] :
             {std::pair("use", ClipKind::use), std::pair("activity", ClipKind::activity),
              std::pair("sequence", ClipKind::sequence)})
            if (clip.name.empty() && item.IsObject() && text(item, key, clip.name))
                clip.kind = kind;
        if (clip.name.empty() || (timed && !real(item, "at_s", clip.at_s)))
        {
            problems.push_back(where + ": \"" + name + "\" needs a use, an activity or a sequence in each row" +
                               (timed ? ", and at_s" : ""));
            return false;
        }
        if (item.HasMember("until_s") && (!real(item, "until_s", clip.until_s) || clip.until_s <= 0))
        {
            problems.push_back(where + ": \"" + name + "\" has an until_s that is no time above 0");
            return false;
        }
        out.push_back(std::move(clip));
    }
    return true;
}

// Words, each with the value it stands for.
template <class Value>
using Words = std::vector<std::pair<std::string_view, Value>>;
const Words<Wanted> kWanted = {{"any", Wanted::any}, {"yes", Wanted::yes}, {"no", Wanted::no}};

template <class Value>
bool read_word(const Json& row, const char* name, const Words<Value>& words,
               Value& out, const std::string& where, Problems& problems)
{
    std::string found;
    std::string known;
    const bool given = text(row, name, found);
    for (const auto& [word, value] : words)
    {
        if (given && word == found)
        {
            out = value;
            return true;
        }
        known += (known.empty() ? "" : ", ") + std::string(word);
    }
    problems.push_back(where + ": \"" + name + "\" has to be 1 of " + known);
    return false;
}

// Reads every row of a list. `read` gets the row, where it stands and the value to fill.
template <class Row, class Read>
bool read_rows(const Json& object, const char* name, const std::string& above, std::vector<Row>& out,
               Problems& problems, const Read& read)
{
    const Json* const list = list_of(object, name, above, problems);
    if (!list)
        return false;
    bool good = true;
    for (const Json& item : list->GetArray())
    {
        const std::string where = above + "." + name + "." + std::to_string(out.size());
        if (!item.IsObject())
        {
            problems.push_back(where + " is not a table");
            return false;
        }
        Row row;
        good = read(item, where, row) && good;
        out.push_back(std::move(row));
    }
    return good;
}

bool in_band(double value, double least, double most)
{
    return value >= least && (most <= 0 || value <= most);
}

bool shares(const std::vector<std::string>& some, const std::vector<std::string>& others)
{
    return std::any_of(some.begin(), some.end(), [&](const std::string& at) {
        return std::find(others.begin(), others.end(), at) != others.end();
    });
}

bool read_dodge(const Json& item, const std::string& where, DodgeRow& row, Problems& problems)
{
    bool good = read_numbers(item,
                             {{"least", &row.least},
                              {"most", &row.most},
                              {"angle_low", &row.angle_low},
                              {"angle_high", &row.angle_high},
                              {"chance", &row.chance, NumberRule::share}},
                             {"schedule", "activity", "moves", "against"}, where, problems);
    good = read_text(item, "schedule", row.schedule, where, problems) && good;
    good = read_text(item, "activity", row.activity, where, problems) && good;
    good = read_texts(item, "against", row.against, where, problems) && good;
    if (const Json* const moves = list_of(item, "moves", where, problems))
        for (const Json& way : moves->GetArray())
            if (way.IsNumber())
                row.moves.push_back(way.GetDouble());
    if (!row.moves.empty())
        return good;
    problems.push_back(where + ": \"moves\" names no way in degrees");
    return false;
}

bool read_stride(const Json& item, const std::string& where, StrideRow& row, Problems& problems)
{
    bool good = read_numbers(item,
                             {{"least", &row.least},
                              {"most", &row.most},
                              {"travel", &row.travel, NumberRule::any},
                              {"turn", &row.turn},
                              {"angle", &row.angle},
                              {"chance", &row.chance, NumberRule::share}},
                             {"clips", "goals", "first", "to_cover", "shot_at", "watched", "flees"}, where, problems);
    good = read_clips(item, "clips", row.clips, where, problems) && good;
    good = read_texts(item, "goals", row.goals, where, problems) && good;
    good = read_word<Wanted>(item, "first", kWanted, row.first, where, problems) && good;
    good = read_word<Wanted>(item, "to_cover", kWanted, row.to_cover, where, problems) && good;
    good = read_word<Wanted>(item, "shot_at", kWanted, row.shot_at, where, problems) && good;
    good = read_word<Wanted>(item, "watched", kWanted, row.watched, where, problems) && good;
    return read_word<Wanted>(item, "flees", kWanted, row.flees, where, problems) && good;
}

bool read_act(const Json& item, const std::string& where, ActRow& row, Problems& problems)
{
    bool good = read_numbers(item, {{"within", &row.within, NumberRule::above_zero}, {"seconds", &row.seconds}},
                             {"order", "begin", "loop", "end", "cut"}, where, problems);
    good = read_text(item, "order", row.order, where, problems) && good;
    good = read_clips(item, "begin", row.begin, where, problems) && good;
    good = read_clips(item, "loop", row.loop, where, problems, false, true) && good;
    good = read_clips(item, "end", row.end, where, problems) && good;
    return read_clips(item, "cut", row.cut, where, problems) && good;
}

bool read_cover_flinch(const Json& item, const std::string& where, CoverFlinchRow& row, Problems& problems)
{
    bool good = read_numbers(item, {{"chance", &row.chance, NumberRule::share}, {"again_s", &row.again_s}},
                             {"side", "clips"}, where, problems);
    good = read_word<Side>(item, "side", {{"any", Side::any}, {"left", Side::left}, {"right", Side::right}}, row.side,
                           where, problems) &&
           good;
    return read_clips(item, "clips", row.clips, where, problems) && good;
}

bool read_drop(const Json& item, const std::string& where, DropRow& row, Problems& problems)
{
    bool good = read_numbers(item, {{"share", &row.share, NumberRule::share}}, {"parts", "chance"}, where, problems);
    good = read_texts(item, "parts", row.parts, where, problems) && good;
    return read_curve(item, "chance", row.chance, where, problems) && good;
}

bool read_flinch(const Json& item, const std::string& where, FlinchRow& row, Problems& problems)
{
    bool good = read_numbers(item, {{"share", &row.share, NumberRule::share}, {"again_s", &row.again_s}},
                             {"on", "parts", "moving", "crouched", "relaxed", "clips", "layer", "chance"}, where,
                             problems);
    good = read_word<FlinchCause>(item, "on",
                                  {{"hit", FlinchCause::hit},
                                   {"near_miss", FlinchCause::near_miss},
                                   {"burning", FlinchCause::burning}},
                                  row.cause, where, problems) &&
           good;
    good = read_texts(item, "parts", row.parts, where, problems) && good;
    good = read_word<Wanted>(item, "moving", kWanted, row.moving, where, problems) && good;
    good = read_word<Wanted>(item, "crouched", kWanted, row.crouched, where, problems) && good;
    good = read_word<Wanted>(item, "relaxed", kWanted, row.relaxed, where, problems) && good;
    good = read_flag(item, "layer", row.layer, where, problems) && good;
    good = read_curve(item, "chance", row.chance, where, problems) && good;
    return read_clips(item, "clips", row.clips, where, problems) && good;
}

bool read_daze(const Json& item, const std::string& where, DazeRow& row, Problems& problems)
{
    bool good = read_numbers(item,
                             {{"from", &row.from, NumberRule::share}, {"stress", &row.stress, NumberRule::share}},
                             {"hold_fire", "stops", "schedule", "activity", "clips"}, where, problems);
    good = read_flag(item, "hold_fire", row.hold_fire, where, problems) && good;
    good = read_flag(item, "stops", row.stops, where, problems) && good;
    good = read_text(item, "schedule", row.schedule, where, problems) && good;
    good = read_text(item, "activity", row.activity, where, problems) && good;
    return read_clips(item, "clips", row.clips, where, problems) && good;
}

bool read_wound(const Json& item, const std::string& where, WoundRow& row, Problems& problems)
{
    bool good = read_numbers(item,
                             {{"share", &row.share, NumberRule::share},
                              {"speed_least", &row.speed_least},
                              {"speed_most", &row.speed_most},
                              {"limps_s", &row.limps_s},
                              {"limp_stress", &row.limp_stress, NumberRule::share}},
                             {"parts", "crouched", "chance", "clips", "down", "disables"}, where, problems);
    good = read_word<Wanted>(item, "crouched", kWanted, row.crouched, where, problems) && good;
    good = read_texts(item, "parts", row.parts, where, problems) && good;
    good = read_curve(item, "chance", row.chance, where, problems) && good;
    if (member(item, "disables"))
        good = read_curve(item, "disables", row.disables, where, problems) && good;
    good = read_flag(item, "down", row.down, where, problems) && good;
    return read_clips(item, "clips", row.clips, where, problems) && good;
}

bool read_end(const Json& item, const std::string& where, EndRow& row, Problems& problems)
{
    bool good = read_numbers(item, {{"after_s", &row.after_s}}, {"when", "chance", "does"}, where, problems);
    good = read_word<Ending>(item, "when",
                             {{"alone", Ending::alone}, {"friends", Ending::friends}, {"shot_at", Ending::shot_at}},
                             row.when, where, problems) &&
           good;
    good = read_curve(item, "chance", row.chance, where, problems) && good;
    return read_word<bool>(item, "does", {{"rearms", true}, {"flees", false}}, row.rearms, where, problems) && good;
}

bool read_rider(const Json& item, const std::string& where, RiderRow& row, Problems& problems)
{
    bool good = read_texts(item, "goals", row.goals, where, problems);
    good = read_word<Wanted>(item, "exposed", kWanted, row.exposed, where, problems) && good;
    return read_word<Wanted>(item, "watched", kWanted, row.watched, where, problems) && good;
}

bool read_exploit(const Json& item, const std::string& where, ExploitRow& row, Problems& problems)
{
    bool good = read_numbers(item,
                             {{"strength", &row.strength, NumberRule::share},
                              {"least", &row.least},
                              {"most", &row.most},
                              {"mobility", &row.mobility, NumberRule::share},
                              {"chance", &row.chance, NumberRule::share}},
                             {"answers", "in_cover", "sees", "morale", "with_order", "does", "purpose", "rate"},
                             where, problems);
    good = read_texts(item, "answers", row.answers, where, problems) && good;
    good = read_texts(item, "morale", row.morale, where, problems) && good;
    good = read_word<Wanted>(item, "in_cover", kWanted, row.in_cover, where, problems) && good;
    good = read_word<Wanted>(item, "sees", kWanted, row.sees, where, problems) && good;
    good = read_flag(item, "with_order", row.with_order, where, problems) && good;
    good = read_text(item, "purpose", row.purpose, where, problems) && good;
    good = read_text(item, "rate", row.rate, where, problems) && good;
    return read_word<Deed>(item, "does",
                           {{"fire", Deed::fire},
                            {"close", Deed::close},
                            {"flank", Deed::flank},
                            {"ordnance", Deed::ordnance},
                            {"melee", Deed::melee}},
                           row.deed, where, problems) &&
           good;
}
} // namespace

double curve_at(const Curve& curve, double x)
{
    if (curve.empty())
        return 0;
    if (x <= curve.front().first)
        return curve.front().second;
    for (std::size_t i = 1; i < curve.size(); ++i)
        if (const auto& [from, low] = curve[i - 1]; x <= curve[i].first)
            return low + (curve[i].second - low) * (x - from) / (curve[i].first - from);
    return curve.back().second;
}

bool read_moves(const Json& document, MoveSettings& out, Problems& problems)
{
    const auto with = [&problems](auto read) {
        return [&problems, read](const Json& item, const std::string& where, auto& row) {
            return read(item, where, row, problems);
        };
    };
    const std::string top = "member";
    bool good = read_rows(document, "dodges", top, out.dodges, problems, with(read_dodge));
    good = read_rows(document, "strides", top, out.strides, problems, with(read_stride)) && good;
    good = read_rows(document, "acts", top, out.acts, problems, with(read_act)) && good;
    good = read_rows(document, "cover_flinches", top, out.cover_flinches, problems, with(read_cover_flinch)) && good;
    if (member(document, "flinches"))
        good = read_rows(document, "flinches", top, out.flinches, problems, with(read_flinch)) && good;
    good = read_rows(document, "dazed", top, out.dazed, problems, with(read_daze)) && good;
    good = read_rows(document, "wounds", top, out.wounds, problems, with(read_wound)) && good;
    good = read_rows(document, "exploits", top, out.exploits, problems, with(read_exploit)) && good;
    if (const Json* const faces = table_of(document, "leg_face", problems))
        for (auto row = faces->MemberBegin(); row != faces->MemberEnd(); ++row)
        {
            std::string face;
            good = read_word<std::string>(*faces, row->name.GetString(),
                                          {{"automatic", "automatic"}, {"enemy", "enemy"}, {"path", "path"}}, face,
                                          "member.leg_face", problems) &&
                   good;
            out.leg_face[row->name.GetString()] = std::move(face);
        }
    else
        good = false;
    if (const Json* const cower = table_of(document, "cower", problems))
    {
        const std::string where = "member.cower";
        good = read_numbers(*cower, {{"again_s", &out.cower.again_s, NumberRule::above_zero}},
                            {"schedule", "activity", "chance"}, where, problems) &&
               good;
        good = read_text(*cower, "schedule", out.cower.schedule, where, problems) && good;
        good = read_text(*cower, "activity", out.cower.activity, where, problems) && good;
        good = read_curve(*cower, "chance", out.cower.chance, where, problems) && good;
    }
    else
        good = false;
    if (member(document, "disarms"))
        if (const Json* const drops = table_of(document, "disarms", problems))
        {
            const std::string where = "member.disarms";
            DisarmRule& rule = out.disarms;
            good = read_numbers(*drops,
                                {{"reach", &rule.reach}, {"retry_s", &rule.retry_s}, {"gives_up_s", &rule.gives_up_s}},
                                {"hits", "clips"}, where, problems) &&
                   good;
            good = read_clips(*drops, "clips", rule.clips, where, problems, true) && good;
            good = read_rows(*drops, "hits", where, rule.hits, problems, with(read_drop)) && good;
        }
    if (const Json* const yields = table_of(document, "surrender", problems))
    {
        const std::string where = "member.surrender";
        good = read_text(*yields, "order", out.surrender.order, where, problems) && good;
        good = read_clips(*yields, "clips", out.surrender.clips, where, problems, true, true) && good;
        good = read_clips(*yields, "pose", out.surrender.pose, where, problems, false, true) && good;
        good = read_rows(*yields, "ends", where, out.surrender.ends, problems, with(read_end)) && good;
    }
    else
        good = false;
    if (const Json* const rides = table_of(document, "rides", problems))
    {
        const std::string where = "member.rides";
        good = read_numbers(*rides,
                            {{"gap_s", &out.rides.gap_s}, {"cost", &out.rides.cost, NumberRule::above_zero}},
                            {"fire", "who"}, where, problems) &&
               good;
        good = read_flag(*rides, "fire", out.rides.fire, where, problems) && good;
        good = read_rows(*rides, "who", where, out.rides.who, problems, with(read_rider)) && good;
    }
    else
        good = false;
    return good;
}

bool may_dodge(const DodgeLimits& limits, double now)
{
    if (!limits.known || limits.blocked)
        return false;
    const int count = now - limits.began > limits.period ? 0 : limits.count;
    return count < limits.most && now - limits.last >= limits.gap;
}

double turn_between(double a, double b)
{
    return std::abs(std::remainder(a - b, 360.0));
}

double heading(const Vec3& way)
{
    return std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)) * kDegrees;
}

const DodgeRow* pick_dodge(const MoveSettings& settings, const std::vector<std::string_view>& names, double facing,
                           const Vec3& to_threat, const HasActivity& has_activity)
{
    const double away = length(Vec3{to_threat.x, to_threat.y, 0});
    const double bearing = heading(to_threat);
    for (const DodgeRow& row : settings.dodges)
    {
        const bool meant = row.against.empty() ||
                           std::any_of(row.against.begin(), row.against.end(), [&](const std::string& kind) {
                               return !kind.empty() && std::find(names.begin(), names.end(), kind) != names.end();
                           });
        const bool right_way = std::all_of(row.moves.begin(), row.moves.end(), [&](double way) {
            const double angle = turn_between(facing + way, bearing);
            return angle >= row.angle_low && angle <= row.angle_high;
        });
        if (meant && right_way && in_band(away, row.least, row.most) && has_activity(row.activity))
            return &row;
    }
    return nullptr;
}

const DodgeRow* pick_dodge_toward(const MoveSettings& settings, double facing, double goal, double angle,
                                  const HasActivity& has_activity)
{
    for (const DodgeRow& row : settings.dodges)
        if (std::all_of(row.moves.begin(), row.moves.end(),
                        [&](double way) { return turn_between(facing + way, goal) <= angle; }) &&
            has_activity(row.activity))
            return &row;
    return nullptr;
}

bool fits(const StrideRow& row, const StrideCase& his)
{
    return (row.goals.empty() || std::find(row.goals.begin(), row.goals.end(), his.goal) != row.goals.end()) &&
           in_band(his.away, row.least, row.most) &&
           turn_between(his.facing, his.heading - row.travel) <= row.turn && agrees(row.first, his.first) &&
           agrees(row.to_cover, his.to_cover) && agrees(row.shot_at, his.shot_at) &&
           agrees(row.watched, his.watched) && agrees(row.flees, his.flees);
}

const ActRow* pick_act(const MoveSettings& settings, std::string_view order)
{
    const auto at = std::find_if(settings.acts.begin(), settings.acts.end(),
                                 [&](const ActRow& row) { return row.order == order; });
    return at == settings.acts.end() ? nullptr : &*at;
}

Side side_of(const Vec3& to_threat, const Vec3& to_corner)
{
    const float cross = to_threat.x * to_corner.y - to_threat.y * to_corner.x;
    return cross > 0 ? Side::left : cross < 0 ? Side::right : Side::any;
}

const DazeRow* pick_daze(const MoveSettings& settings, double strength)
{
    const DazeRow* best = nullptr;
    for (const DazeRow& row : settings.dazed)
        if (strength > 0 && strength >= row.from && (!best || row.from > best->from))
            best = &row;
    return best;
}

const WoundRow* pick_wound(const MoveSettings& settings, const Wound& wound, double speed, bool crouched)
{
    for (const WoundRow& row : settings.wounds)
        if (std::find(row.parts.begin(), row.parts.end(), wound.part) != row.parts.end() &&
            wound.share >= row.share && in_band(speed, row.speed_least, row.speed_most) &&
            agrees(row.crouched, crouched))
            return &row;
    return nullptr;
}

bool may_ride(const RideRule& rule, std::string_view goal, bool exposed, bool watched)
{
    return std::any_of(rule.who.begin(), rule.who.end(), [&](const RiderRow& row) {
        return (row.goals.empty() || std::find(row.goals.begin(), row.goals.end(), goal) != row.goals.end()) &&
               agrees(row.exposed, exposed) && agrees(row.watched, watched);
    });
}

bool fits(const ExploitRow& row, const Opening& opening, const ExploitCase& his)
{
    // An order comes first: against it he neither goes nor charges.
    const bool stays = row.deed == Deed::fire || row.deed == Deed::ordnance;
    return opening.worth >= row.strength && agrees(row.in_cover, his.in_cover) && agrees(row.sees, his.sees) &&
           in_band(his.away, row.least, row.most) && (his.mobility < 0 || his.mobility >= row.mobility) &&
           (!his.has_order || (row.with_order && stays)) &&
           (row.morale.empty() || std::find(row.morale.begin(), row.morale.end(), his.morale) != row.morale.end()) &&
           shares(row.answers, opening.answers);
}
} // namespace npci
