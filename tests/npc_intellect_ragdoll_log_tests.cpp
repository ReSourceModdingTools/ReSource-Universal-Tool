// Tests of plugins/npc_intellect/remains/ragdoll_log_core: the angles of the joints, how far they are past their
// limits or pulled apart, and the rows of the file.
#include "../plugins/npc_intellect/data/settings_json.hpp"
#include "../plugins/npc_intellect/remains/ragdoll_log_core.hpp"
#include "npc_intellect_tests.hpp"

#include <cmath>
#include <limits>
#include <numbers>
#include <sstream>
#include <string>
#include <vector>

using namespace npci;
using npci_tests::check;

namespace
{
constexpr double kPi = std::numbers::pi;

double rad(double degrees)
{
    return degrees * kPi / 180;
}

bool near_to(double a, double b, double by = 0.01)
{
    return std::fabs(a - b) < by;
}

// A turn about an axis of length 1.
Turn about(const Vec3& axis, double degrees)
{
    const double half = rad(degrees) / 2;
    const float s = float(std::sin(half));
    return {float(std::cos(half)), axis.x * s, axis.y * s, axis.z * s};
}

const Vec3 kX{1, 0, 0}, kY{0, 1, 0}, kZ{0, 0, 1};

JointAxis limits(const Vec3& axis, double low, double high)
{
    return {axis, float(rad(low)), float(rad(high)), 0.2f};
}

// Both bodies stand turned in the world, as they do in a model.
const Turn kReference = about(kZ, 40) * about(kX, 25);
const Turn kMoved = about(kY, -70) * about(kZ, 15);

RagdollJoint joint_of(JointKind kind, std::vector<JointAxis> axes)
{
    return {kind, inverse(kReference) * kMoved, std::move(axes)};
}

// The moved body after a turn about an axis that is fixed to the reference body.
Turn moved_by(const Vec3& axis, double degrees)
{
    return kReference * about(axis, degrees) * inverse(kReference) * kMoved;
}

void angles()
{
    const RagdollJoint ball = joint_of(JointKind::ball, {limits(kX, -10, 10), limits(kY, -20, 45), limits(kZ, -5, 5)});
    std::vector<double> found = joint_angles(ball, kReference, kMoved);
    check(found.size() == 3 && near_to(found[0], 0) && near_to(found[1], 0) && near_to(found[2], 0),
          "ragdoll log: a ball joint in the pose of its model has no angle");
    found = joint_angles(ball, kReference, moved_by(kY, 30));
    check(near_to(found[0], 0) && near_to(found[1], -rad(30)) && near_to(found[2], 0),
          "ragdoll log: a ball joint turned about 1 axis shows it on that axis alone");
    Turn other = moved_by(kY, 30);
    other = {-other.w, -other.x, -other.y, -other.z};
    check(near_to(joint_angles(ball, kReference, other)[1], -rad(30)),
          "ragdoll log: both ways to write 1 turn give the same angle");
    const Turn world = about(kX, 77) * about(kZ, -130);
    check(near_to(joint_angles(ball, world * kReference, world * moved_by(kZ, -50))[2], rad(50)),
          "ragdoll log: how the whole body lies does not change an angle");

    const RagdollJoint hinge = joint_of(JointKind::hinge, {limits(kZ, 0, 120)});
    bool good = true;
    for (const double turn : {-170.0, -90.0, -20.0, 0.0, 35.0, 90.0, 175.0})
        good = good && near_to(joint_angles(hinge, kReference, moved_by(kZ, turn))[0], -rad(turn));
    check(good, "ragdoll log: a hinge gives its angle over the whole circle");
}

// The game keeps the rest of a ball joint as x, y, z, w and that of a hinge as w, x, y, z. Read in the wrong order a
// body in its rest pose would seem bent.
void order_of_the_rest()
{
    const Turn rest = joint_of(JointKind::ball, {}).rest;
    const Turn ball = turn_of({rest.x, rest.y, rest.z, rest.w}, 3), hinge = turn_of({rest.w, rest.x, rest.y, rest.z}, 0);
    for (const Turn& read : {ball, hinge})
        check(read.w == rest.w && read.x == rest.x && read.y == rest.y && read.z == rest.z,
              "ragdoll log: both orders of the rest give the same turn");
    RagdollJoint joint = joint_of(JointKind::ball, {limits(kX, -10, 10), limits(kY, -10, 10), limits(kZ, -10, 10)});
    joint.rest = ball;
    for (const double angle : joint_angles(joint, kReference, kMoved))
        check(near_to(angle, 0), "ragdoll log: a ball joint in its rest pose is not bent");

    std::string source;
    rapidjson::Document bindings;
    std::string error;
    check(read_file(npci_tests::profile_folder() / "bindings.json", source) &&
              parse_json(source, bindings, error),
          "ragdoll log: the shipped bindings load");
    int builds = 0;
    for (const auto& build : bindings["builds"].GetArray())
        if (build.HasMember("values") && build["values"].HasMember("physics_joint_type"))
        {
            ++builds;
            const auto& w = build["values"]["physics_rest_w"];
            check(w["motor"].GetInt() == 3 && w["hinge"].GetInt() == 0, "ragdoll log: the bindings tell both orders");
        }
    check(builds > 0, "ragdoll log: a build has joints");
}

void limits_and_gaps()
{
    check(past_limit(rad(9), rad(-10), rad(10)) == 0 && near_to(past_limit(rad(25), rad(-10), rad(10)), rad(15)) &&
              near_to(past_limit(rad(-14), rad(-10), rad(10)), rad(4)),
          "ragdoll log: degrees past a limit on either side");
    check(near_to(past_limit(rad(-175), rad(90), rad(170)), rad(15)), "ragdoll log: past a limit the shorter way round");
    check(past_limit(rad(25), rad(10), rad(-10)) == 0, "ragdoll log: limits that are off are never passed");

    JointEnds ends;
    ends.reference = {kReference, {100, 200, 300}, {}, {}};
    ends.reference_anchor = {4, 0, 1};
    ends.moved_anchor = {-3, 2, 0};
    const Vec3 on = turned(kReference, ends.reference_anchor), off = turned(kMoved, ends.moved_anchor);
    ends.moved = {kMoved, {100 + on.x - off.x, 200 + on.y - off.y, 300 + on.z - off.z}, {}, {}};
    check(near_to(joint_gap(ends), 0, 0.001), "ragdoll log: a joint that holds has no gap");
    ends.moved.at.z += 2.5f;
    check(near_to(joint_gap(ends), 2.5, 0.001), "ragdoll log: a joint pulled apart shows by how much");
}

std::vector<rapidjson::Document> parsed(const std::string& rows, bool& good)
{
    std::vector<rapidjson::Document> out;
    std::istringstream lines(rows);
    std::string error;
    for (std::string line; std::getline(lines, line);)
        good = parse_json(line, out.emplace_back(), error) && good;
    return out;
}

double number(const Json& row, const char* name)
{
    double out = std::numeric_limits<double>::quiet_NaN();
    real(row, name, out);
    return out;
}

void rows()
{
    RagdollLog log;
    RagdollLogSettings settings;
    settings.samples_per_second = 4;
    log.configure(settings);
    const int body = 0, late = 0;
    std::vector<RagdollPart> parts(2);
    parts[0].bone = "hip";
    parts[1] = {"knee \"left\"", 0, 5, joint_of(JointKind::hinge, {limits(kZ, 0, 120)})};
    const auto posed = [](double turn, float gap) {
        std::vector<RagdollMoment> out(2);
        out[1].ends.reference.turn = kReference;
        out[1].ends.moved = {moved_by(kZ, turn), {gap, 0, 0}, {}, {}};
        out[1].body = out[1].ends.moved;
        out[1].body.velocity = {3, 4, 0};
        out[1].pushed = {turn > 0 ? 1 : 0};
        return out;
    };
    log.begin(&body, "mdl/a.rmdl", parts, {{10, 0, -20}, 7});
    check(log.due(&body, 100), "ragdoll log: the first moment is written");
    log.sample(&body, 100, posed(30, 1));
    check(!log.due(&body, 100.2) && log.due(&body, 100.25), "ragdoll log: then so many times per second");
    log.sample(&body, 100.25, posed(-60, 0));
    log.end(&body, 101.5, posed(12, 0.5f), true);
    check(!log.known(&body) && !log.due(&body, 200), "ragdoll log: a body at rest is not written any more");

    bool good = true;
    std::vector<rapidjson::Document> read = parsed(log.take_rows(), good);
    check(good && read.size() == 4 && log.take_rows().empty(), "ragdoll log: every row is a JSON object of its own");
    if (!good || read.size() != 4)
        return;
    check(read[0]["push"].Size() == 3 && read[0]["push"][2].GetDouble() == -20 && read[0]["push_bone"].GetInt() == 7,
          "ragdoll log: the start says what push the body began with");
    std::string bone;
    text(read[0]["parts"][1], "bone", bone);
    check(bone == "knee \"left\"" && near_to(read[0]["parts"][1]["axes"][0]["limits"][1].GetDouble(), 120),
          "ragdoll log: the start names the bones and their limits in degrees");
    const Json& part = read[1]["parts"][1];
    check(near_to(part["angles"][0].GetDouble(), -30) && near_to(part["over"][0].GetDouble(), 30) &&
              near_to(number(part, "apart"), 1) && near_to(number(part, "speed"), 5) && part["pushed"][0].GetInt() == 1,
          "ragdoll log: a sample holds angle, degrees over, gap, speed and what the game does");
    text(read[3], "worst_joint", bone);
    check(bone == "knee \"left\"" && near_to(number(read[3], "over"), 12) && near_to(number(read[3], "apart"), 0.5) &&
              near_to(number(read[3], "fall_over"), 30) && near_to(number(read[3], "fall_apart"), 1) &&
              near_to(number(read[3], "seconds"), 1.5) && read[3]["rested"].GetBool() && read[3]["sound"].GetBool(),
          "ragdoll log: the summary holds the worst joint at rest and of the whole fall");

    log.begin(&late, "", parts);
    log.end(&late, 5, posed(0, std::numeric_limits<float>::quiet_NaN()), false);
    read = parsed(log.take_rows(), good);
    check(good && read.size() == 2 && !read[1]["rested"].GetBool() && !read[1]["sound"].GetBool() &&
              number(read[1], "seconds") == 0,
          "ragdoll log: a body removed at once, with broken numbers, still gives a readable summary");

    settings.enabled = false;
    log.configure(settings);
    log.begin(&body, "", parts);
    check(!log.known(&body) && log.take_rows().empty(), "ragdoll log: switched off it writes nothing");
}

// A fall has to be calculated again from its rows, so the steps are written with every digit.
void steps()
{
    RagdollLog log;
    RagdollLogSettings settings;
    settings.samples_per_second = 4;
    log.configure(settings);
    const int body = 0;
    std::vector<RagdollPart> parts(2);
    parts[1] = {"knee", 0, 5, joint_of(JointKind::hinge, {limits(kZ, 0, 120)})};
    log.begin(&body, "", parts);
    check(!log.step_due(&body, 0.1f), "ragdoll log: steps are not written unless they are asked for");
    log.end(&body, 0, {}, false);
    settings.every_step = true;
    settings.step_seconds = 0.35;
    settings.later_steps_per_second = 2;
    settings.later_seconds = 1.6;
    log.configure(settings);
    log.begin(&body, "", parts);
    log.take_rows();

    RagdollStep step;
    step.length = 0.1f;
    step.gravity = {0, 0, -750};
    step.parts.resize(2);
    StepPart& knee = step.parts[1];
    knee.body.before.turn = kReference;
    knee.body.before.spin = {0.1f, -2, 3};
    knee.body.mass = 5;
    knee.body.steady_force = {1, 0, 0};
    knee.body.force = {8, 0, -3750};
    knee.body.inertia = {2, 0, 0, 0, 0, 3, 0, 0, 0, 0, 7, 0};
    knee.body.before.at = {1234.56787f, 0, 0};
    knee.limits = {{0, 0.5f, -1, 1}};
    knee.body_bytes = std::string("\x01\xaf", 2);
    // What the game adds itself, -spin x (inertia * spin), and a push of 11 about x.
    const Vec3 w = knee.body.before.spin, own = turned(inverse(kReference), w);
    const Vec3 l = turned(kReference, {2 * own.x, 3 * own.y, 7 * own.z});
    knee.body.torque = {11 - (w.y * l.z - w.z * l.y), -(w.z * l.x - w.x * l.z), -(w.x * l.y - w.y * l.x)};
    StepContact contact;
    contact.part = 1;
    contact.with = StepContact::With::part;
    contact.other_part = 0;
    contact.normal = kZ;
    step.contacts = {contact, {}};
    int written = 0;
    for (int i = 0; i < 30; ++i)
        if (log.step_due(&body, step.length))
        {
            check(log.first_step(&body) == (written == 0), "ragdoll log: the first step is known");
            log.step(&body, step);
            ++written;
        }
    // 0 to 0.3 each, then 0.4, 0.9 and 1.4 seconds.
    check(written == 7, "ragdoll log: every step at first, then so many until the end");
    bool good = true;
    const std::vector<rapidjson::Document> read = parsed(log.take_rows(), good);
    check(good && int(read.size()) == written, "ragdoll log: every step is a row");
    if (!good || int(read.size()) != written)
        return;
    const Json& part = read[0]["parts"][1];
    check(part["at"][0].GetFloat() == 1234.56787f, "ragdoll log: a step keeps every digit");
    check(near_to(part["force"][0].GetDouble(), 7) && near_to(part["force"][2].GetDouble(), 0) &&
              near_to(part["torque"][0].GetDouble(), 11, 0.001) && near_to(part["torque"][1].GetDouble(), 0, 0.001) &&
              near_to(part["torque"][2].GetDouble(), 0, 0.001),
          "ragdoll log: weight, own spin and steady forces are not counted as a push");
    std::string bytes;
    text(part, "body_bytes", bytes);
    check(bytes == "01af", "ragdoll log: the first step has the body as the game has it");
    check(part.HasMember("limits") && !read[1]["parts"][1].HasMember("limits"),
          "ragdoll log: limits are written when they change");
    const Json& contacts = read[0]["contacts"];
    check(contacts.Size() == 2 && contacts[0]["other"].GetInt() == 0 && !contacts[1].HasMember("other") &&
              !contacts[1].HasMember("body"),
          "ragdoll log: a contact says what the part touches");
}

void shipped()
{
    std::string source;
    RagdollLogSettings settings;
    Problems problems;
    check(read_file(npci_tests::profile_folder() / "ragdoll-log.json", source) &&
              read_ragdoll_log_settings(source, settings, problems) && problems.empty() && !settings.folder.empty(),
          "ragdoll log: the shipped settings load");
    check(!settings.every_step, "ragdoll log: the steps are off in what is shipped");
}

const npci_tests::Suite kSuite("ragdoll log", [] {
    angles();
    order_of_the_rest();
    limits_and_gaps();
    rows();
    steps();
    shipped();
});
} // namespace
