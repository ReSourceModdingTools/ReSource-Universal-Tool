#include "ragdoll_log_core.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

#include "../actuation/number_fields.hpp"
#include "vendor/rapidjson/stringbuffer.h"
#include "vendor/rapidjson/writer.h"

namespace npci
{
namespace
{
constexpr double kPi = std::numbers::pi;
// The game takes a smaller turn than this for none.
constexpr double kNoTurn = 0.001;

double degrees(double radians)
{
    return radians * 180 / kPi;
}

double dot(const Turn& turn, const Vec3& axis)
{
    return double(turn.x) * axis.x + double(turn.y) * axis.y + double(turn.z) * axis.z;
}

// 1 row of the file. A number that is none is written as null, so the row stays readable.
class RowText
{
  public:
    explicit RowText(const char* kind, std::uint64_t id)
    {
        writer_.SetMaxDecimalPlaces(3);
        writer_.StartObject();
        name("row").text(kind).name("id");
        writer_.Uint64(id);
    }
    RowText& name(const char* key)
    {
        writer_.Key(key);
        return *this;
    }
    RowText& text(const std::string& value)
    {
        writer_.String(value.c_str(), static_cast<rapidjson::SizeType>(value.size()));
        return *this;
    }
    RowText& number(double value)
    {
        // Rounded here as well: the writer cuts digits off, it does not round.
        if (std::isfinite(value))
            writer_.Double(std::round(value * 1000) / 1000 + 0.0);
        else
            writer_.Null();
        return *this;
    }
    RowText& whole(int value)
    {
        writer_.Int(value);
        return *this;
    }
    RowText& yes(bool value)
    {
        writer_.Bool(value);
        return *this;
    }
    RowText& open_list()
    {
        writer_.StartArray();
        return *this;
    }
    RowText& close_list()
    {
        writer_.EndArray();
        return *this;
    }
    RowText& open()
    {
        writer_.StartObject();
        return *this;
    }
    RowText& close()
    {
        writer_.EndObject();
        return *this;
    }
    void add_to(std::string& out)
    {
        writer_.EndObject();
        out.append(buffer_.GetString(), buffer_.GetSize());
        out += '\n';
    }

  private:
    rapidjson::StringBuffer buffer_;
    rapidjson::Writer<rapidjson::StringBuffer> writer_{buffer_};
};

const char* kind_name(JointKind kind)
{
    return kind == JointKind::ball ? "ball" : kind == JointKind::hinge ? "hinge" : "none";
}
} // namespace

bool read_ragdoll_log_settings(std::string_view text_in, RagdollLogSettings& out, Problems& problems)
{
    rapidjson::Document document;
    if (!open_settings(text_in, "npc-intellect-ragdoll-log-v1", document, problems))
        return false;
    RagdollLogSettings read;
    bool good = read_numbers(document, {{"samples_per_second", &read.samples_per_second, NumberRule::above_zero}},
                             {"format", "about", "enabled", "folder"}, "ragdoll log", problems);
    if (!text(document, "folder", read.folder) || read.folder.empty())
    {
        problems.push_back("ragdoll log: \"folder\" is missing");
        good = false;
    }
    flag(document, "enabled", read.enabled);
    if (good)
        out = read;
    return good;
}

Turn turn_of(const std::array<float, 4>& numbers, std::size_t w_at)
{
    return {numbers[w_at % 4], numbers[w_at == 0 ? 1 : 0], numbers[w_at <= 1 ? 2 : 1], numbers[w_at <= 2 ? 3 : 2]};
}

Turn operator*(const Turn& a, const Turn& b)
{
    return {a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
            a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w};
}

Turn inverse(const Turn& turn)
{
    return {turn.w, -turn.x, -turn.y, -turn.z};
}

Vec3 turned(const Turn& turn, const Vec3& point)
{
    const Turn out = turn * Turn{0, point.x, point.y, point.z} * inverse(turn);
    return {out.x, out.y, out.z};
}

std::vector<double> joint_angles(const RagdollJoint& joint, const Turn& reference, const Turn& moved)
{
    std::vector<double> out;
    if (joint.kind == JointKind::ball)
    {
        const Turn off = joint.rest * (inverse(moved) * reference);
        for (const JointAxis& axis : joint.axes)
        {
            const double part = dot(off, axis.axis);
            out.push_back(std::fabs(part) < kNoTurn ? 0
                                                    : 2 * std::atan2(off.w < 0 ? -part : part, std::fabs(double(off.w))));
        }
    }
    else if (joint.kind == JointKind::hinge)
    {
        const Turn off = (inverse(reference) * moved) * inverse(joint.rest);
        const double size = length({off.x, off.y, off.z});
        for (const JointAxis& axis : joint.axes)
        {
            double angle = 2 * std::atan2(size, dot(off, axis.axis) >= 0 ? double(off.w) : -double(off.w));
            if (angle > kPi)
                angle -= 2 * kPi;
            out.push_back(-angle);
        }
    }
    return out;
}

double past_limit(double angle, double low, double high)
{
    if (low > high || (angle >= low && angle <= high))
        return 0;
    const double below = std::fabs(std::remainder(low - angle, 2 * kPi));
    const double above = std::fabs(std::remainder(angle - high, 2 * kPi));
    return std::min(below, above);
}

double joint_gap(const JointEnds& ends)
{
    const Vec3 a = turned(ends.reference.turn, ends.reference_anchor), b = turned(ends.moved.turn, ends.moved_anchor);
    const Vec3 &p = ends.reference.at, &q = ends.moved.at;
    return length({(p.x - q.x) + (a.x - b.x), (p.y - q.y) + (a.y - b.y), (p.z - q.z) + (a.z - b.z)});
}

void RagdollLog::begin(Key ragdoll, std::string model, std::vector<RagdollPart> parts)
{
    if (!settings_.enabled)
        return;
    Row row;
    row.id = ++last_id_;
    row.model = std::move(model);
    row.parts = std::move(parts);
    write_start(row);
    live_[ragdoll] = std::move(row);
}

void RagdollLog::write_start(const Row& row)
{
    RowText out("start", row.id);
    out.name("model").text(row.model).name("parts").open_list();
    for (const RagdollPart& part : row.parts)
    {
        out.open().name("bone").text(part.bone).name("parent").whole(part.parent).name("mass").number(part.mass);
        out.name("joint").text(kind_name(part.joint.kind));
        if (part.joint.kind != JointKind::none)
        {
            const Turn& rest = part.joint.rest;
            out.name("rest").open_list().number(rest.w).number(rest.x).number(rest.y).number(rest.z).close_list();
            out.name("axes").open_list();
            for (const JointAxis& axis : part.joint.axes)
            {
                out.open().name("axis").open_list();
                out.number(axis.axis.x).number(axis.axis.y).number(axis.axis.z).close_list();
                out.name("limits").open_list().number(degrees(axis.low)).number(degrees(axis.high)).close_list();
                out.name("friction").number(axis.force).close();
            }
            out.close_list();
        }
        out.close();
    }
    out.close_list().add_to(rows_);
}

bool RagdollLog::due(Key ragdoll, double now) const
{
    const auto row = live_.find(ragdoll);
    return row != live_.end() && (row->second.samples == 0 || now >= row->second.next);
}

std::vector<RagdollLog::Reading> RagdollLog::measure(Row& row, const std::vector<RagdollMoment>& moments, Worst& turn,
                                                     Worst& gap) const
{
    std::vector<Reading> out(std::min(moments.size(), row.parts.size()));
    for (std::size_t i = 0; i < out.size(); ++i)
    {
        const RagdollJoint& joint = row.parts[i].joint;
        const RagdollMoment& moment = moments[i];
        Reading& reading = out[i];
        if (!std::isfinite(length(moment.body.at)) || !std::isfinite(length(moment.body.velocity)) ||
            !std::isfinite(length(moment.body.spin)))
            row.sound = false;
        if (joint.kind == JointKind::none)
            continue;
        reading.angles = joint_angles(joint, moment.ends.reference.turn, moment.ends.moved.turn);
        reading.gap = joint_gap(moment.ends);
        if (!std::isfinite(reading.gap))
            row.sound = false;
        else if (gap.part < 0 || reading.gap > gap.amount)
            gap = {static_cast<int>(i), 0, reading.gap};
        for (std::size_t a = 0; a < reading.angles.size(); ++a)
        {
            const double past = past_limit(reading.angles[a], joint.axes[a].low, joint.axes[a].high);
            reading.past.push_back(past);
            if (!std::isfinite(past))
                row.sound = false;
            else if (turn.part < 0 || past > turn.amount)
                turn = {static_cast<int>(i), static_cast<int>(a), past};
        }
    }
    return out;
}

void RagdollLog::sample(Key ragdoll, double now, const std::vector<RagdollMoment>& moments)
{
    const auto found = live_.find(ragdoll);
    if (found == live_.end())
        return;
    Row& row = found->second;
    if (row.samples++ == 0)
        row.started = now;
    row.next = now + 1 / settings_.samples_per_second;
    const std::vector<Reading> readings = measure(row, moments, row.fall_turn, row.fall_gap);
    RowText out("sample", row.id);
    out.name("s").number(now - row.started).name("parts").open_list();
    for (std::size_t i = 0; i < readings.size(); ++i)
    {
        const RagdollMoment& moment = moments[i];
        out.open().name("speed").number(length(moment.body.velocity));
        out.name("spin").number(degrees(length(moment.body.spin)));
        if (row.parts[i].joint.kind != JointKind::none)
        {
            out.name("apart").number(readings[i].gap).name("angles").open_list();
            for (const double angle : readings[i].angles)
                out.number(degrees(angle));
            out.close_list().name("over").open_list();
            for (const double past : readings[i].past)
                out.number(degrees(past));
            out.close_list().name("pushed").open_list();
            for (const int state : moment.pushed)
                out.whole(state);
            out.close_list();
        }
        out.close();
    }
    out.close_list().add_to(rows_);
}

void RagdollLog::end(Key ragdoll, double now, const std::vector<RagdollMoment>& moments, bool rested)
{
    const auto found = live_.find(ragdoll);
    if (found == live_.end())
        return;
    Row& row = found->second;
    Worst turn, gap;
    measure(row, moments, turn, gap);
    const auto bone = [&](const Worst& worst) { return worst.part < 0 ? std::string() : row.parts[worst.part].bone; };
    // The moment of the end counts for the fall too.
    if (turn.amount > row.fall_turn.amount)
        row.fall_turn = turn;
    if (gap.amount > row.fall_gap.amount)
        row.fall_gap = gap;
    RowText out("summary", row.id);
    out.name("model").text(row.model).name("rested").yes(rested);
    out.name("seconds").number(row.samples ? now - row.started : 0);
    out.name("worst_joint").text(bone(turn)).name("axis").whole(turn.axis);
    out.name("over").number(degrees(turn.amount));
    out.name("apart_joint").text(bone(gap)).name("apart").number(gap.amount);
    out.name("fall_worst_joint").text(bone(row.fall_turn)).name("fall_axis").whole(row.fall_turn.axis);
    out.name("fall_over").number(degrees(row.fall_turn.amount));
    out.name("fall_apart_joint").text(bone(row.fall_gap)).name("fall_apart").number(row.fall_gap.amount);
    out.name("sound").yes(row.sound).add_to(rows_);
    live_.erase(found);
}

std::string RagdollLog::take_rows()
{
    return std::exchange(rows_, {});
}

const std::vector<RagdollPart>* RagdollLog::parts(Key ragdoll) const
{
    const auto row = live_.find(ragdoll);
    return row == live_.end() ? nullptr : &row->second.parts;
}

std::vector<RagdollLog::Key> RagdollLog::live() const
{
    std::vector<Key> out;
    for (const auto& [key, row] : live_)
        out.push_back(key);
    return out;
}
} // namespace npci
