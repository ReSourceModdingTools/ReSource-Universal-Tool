// Module `ragdoll_log`: watches every body that falls on this machine, those of the game and the ported ones alike,
// and writes to a file of its own how its joints hold. It only reads. hooks.json lets it run in dev mode only.
// With every_step in ragdoll-log.json it also watches the steps of the physics, which run on other threads.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "ragdoll_log_core.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <initializer_list>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>

#include <Windows.h>

namespace npci
{
namespace
{
constexpr const char* kFile = "ragdoll-log.json";

struct Place
{
    const char* name;
    std::uint32_t size;
    std::uint32_t* at;
};

class RagdollLogModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        std::string missing;
        const auto lacks = [&](const char* name) {
            if (missing.empty())
                missing = name;
        };
        const auto find = [&](std::initializer_list<Place> places) {
            for (const Place& place : places)
            {
                const Field* const field = build.field(place.name);
                if (field && field->size == place.size)
                    *place.at = field->at;
                else
                    lacks(place.name);
            }
        };
        find({{"client_body.header", 8, &at_.header},
              {"model_header.bones", 8, &at_.bones},
              {"model_bones.count", 4, &at_.bone_count},
              {"model_bones.first", 4, &at_.first_bone},
              {"model_bone.name", 4, &at_.bone_name},
              {"ragdoll.count", 4, &at_.count},
              {"ragdoll.part_object", 8, &at_.part_object},
              {"ragdoll.part_joint", 8, &at_.part_joint},
              {"ragdoll.part_parent", 4, &at_.part_parent},
              {"ragdoll.part_bone", 4, &at_.part_bone},
              {"ragdoll.updated", 4, &at_.updated},
              {"physics_object.body", 8, &at_.body},
              {"physics_body.flags", 4, &at_.flags},
              {"physics_body.joints", 8, &at_.joints},
              {"physics_body.position", 12, &at_.position},
              {"physics_body.mass", 4, &at_.mass},
              {"physics_body.turn", 16, &at_.turn},
              {"physics_body.velocity", 12, &at_.velocity},
              {"physics_body.spin", 12, &at_.spin},
              {"physics_joint.kind", 8, &at_.kind},
              {"physics_joint.reference", 8, &at_.reference},
              {"physics_joint.moved", 8, &at_.moved},
              {"physics_joint.reference_anchor", 12, &at_.reference_anchor},
              {"physics_joint.moved_anchor", 12, &at_.moved_anchor},
              {"physics_joint_kind.type", 4, &at_.type},
              {"physics_joint_node.joint", 8, &at_.node_joint},
              {"physics_joint_node.next", 8, &at_.node_next},
              {"physics_motor.count", 4, &at_.motor_count},
              {"physics_motor.axes", 12, &at_.motor.axes},
              {"physics_motor.stops", 4, &at_.motor.stops},
              {"physics_motor.rest", 16, &at_.motor.rest},
              {"physics_hinge.axis", 12, &at_.hinge.axes},
              {"physics_hinge.stop", 4, &at_.hinge.stops},
              {"physics_hinge.rest", 16, &at_.hinge.rest},
              {"physics_stop.force", 4, &at_.stop_force},
              {"physics_stop.low", 4, &at_.stop_low},
              {"physics_stop.high", 4, &at_.stop_high},
              {"physics_stop.state", 4, &at_.stop_state}});
        if (const Field* const name = build.field("model_bones.model"))
            at_.model = *name;
        else
            lacks("model_bones.model");
        for (const auto& [name, out] : {std::pair{"model_bone", &at_.bone_size}, {"ragdoll_part", &at_.part_size},
                                        {"physics_axis", &at_.axis_size}, {"physics_stop", &at_.stop_size}})
            if (!build.size(name, *out))
                lacks(name);
        for (const auto& [name, out] :
             {std::pair{"physics_joint_type.ball", &at_.ball}, {"physics_joint_type.hinge", &at_.hinge_type},
              {"physics_joint_type.motor", &at_.motor_type}, {"physics_body_flag.asleep", &at_.asleep},
              {"physics_rest_w.motor", &at_.motor.rest_w}, {"physics_rest_w.hinge", &at_.hinge.rest_w}})
            if (!build.value(name, *out))
                lacks(name);
        if (!missing.empty())
        {
            plugin::warn("ragdoll log: off, this game build lacks %s", missing.c_str());
            return false;
        }
        self_ = this;
        // Without its removal a body could be read after it is gone.
        const bool good = host.subscribe("ragdoll_remove", reinterpret_cast<void*>(&on_remove),
                                         reinterpret_cast<void**>(&remove_)) &&
                          host.subscribe("ragdoll_start", reinterpret_cast<void*>(&on_start),
                                         reinterpret_cast<void**>(&start_)) &&
                          host.subscribe("ragdoll_update", reinterpret_cast<void*>(&on_update),
                                         reinterpret_cast<void**>(&update_));
        if (!good)
            plugin::warn("ragdoll log: off, a function of the ragdolls cannot be watched");
        else
            watch_steps(host, find, missing);
        return good;
    }

    void unload() override
    {
        const std::lock_guard<std::mutex> held(own_);
        flush();
        if (file_ != INVALID_HANDLE_VALUE)
            CloseHandle(file_);
        file_ = INVALID_HANDLE_VALUE;
        self_ = nullptr;
    }

    void configure(Host& host) override
    {
        std::string source;
        bool changed = false;
        if (!host.data(kFile, source, changed) || (!changed && configured_))
            return;
        RagdollLogSettings next;
        Problems problems;
        const bool good = read_ragdoll_log_settings(source, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (!good)
            return;
        const std::lock_guard<std::mutex> held(own_);
        folder_ = host.game_folder() / std::filesystem::path(std::u8string(next.folder.begin(), next.folder.end()));
        log_.configure(next);
        configured_ = true;
    }

    // A body that fell asleep gets no further update, so those are found here.
    void tick(Host&, double) override
    {
        const std::lock_guard<std::mutex> held(own_);
        for (const void* const ragdoll : log_.live())
            end_if_still(ragdoll);
        flush();
    }

  private:
    using StartFn = bool (*)(void*, void*, void*, const void*, int, const void*, const void*, void*, float);
    using UpdateFn = void (*)(void*, void*);
    using RemoveFn = void (*)(void*);
    using StepFn = void (*)(const void*);

    struct JointPlaces
    {
        std::uint32_t axes = 0, stops = 0, rest = 0;
        std::int64_t rest_w = 0; // the 2 kinds of joint do not keep the numbers of `rest` in the same order
    };
    struct Places
    {
        std::uint32_t header = 0, bones = 0, bone_count = 0, first_bone = 0, bone_name = 0, bone_size = 0;
        std::uint32_t count = 0, part_object = 0, part_joint = 0, part_parent = 0, part_bone = 0, part_size = 0,
                      updated = 0;
        std::uint32_t body = 0, flags = 0, joints = 0, position = 0, mass = 0, turn = 0, velocity = 0, spin = 0;
        std::uint32_t kind = 0, reference = 0, moved = 0, reference_anchor = 0, moved_anchor = 0, type = 0,
                      node_joint = 0, node_next = 0;
        std::uint32_t motor_count = 0, axis_size = 0, stop_size = 0, stop_force = 0, stop_low = 0, stop_high = 0,
                      stop_state = 0;
        JointPlaces motor, hinge;
        Field model;
        std::int64_t ball = 0, hinge_type = 0, motor_type = 0, asleep = 0;
    };
    // What holds 1 part to its parent: the joint, and what limits its turn (a ball has a motor of its own for that).
    struct Holder
    {
        JointKind kind = JointKind::none;
        const void* joint = nullptr;
        const void* limiter = nullptr;
        const JointPlaces* places = nullptr;
        int axes = 0;
    };

    struct StepPlaces
    {
        std::uint32_t body_count = 0, joint_count = 0, contact_count = 0, bodies = 0, joints = 0, length = 0, erp = 0,
                      cfm = 0, gravity = 0, rounds = 0;
        std::uint32_t velocity_before = 0, spin_before = 0, force = 0, torque = 0, steady_force = 0, steady_torque = 0,
                      gravity_share = 0, inertia = 0, tunnel = 0, body_size = 0;
        std::uint32_t joint_flags = 0, joint_size = 0, rows = 0, rows_size = 0;
        std::uint32_t point = 0, normal = 0, depth = 0, mode = 0;
        Field held, surface;
        std::int64_t turned_round = 0;
    };
    struct Member
    {
        const void* ragdoll = nullptr;
        int part = 0;
    };

    // Asked for in the settings only: the step belongs to every body of the physics, so nobody pays for it otherwise.
    template <class Find> void watch_steps(Host& host, const Find& find, const std::string& missing)
    {
        std::string source;
        bool changed = false;
        RagdollLogSettings wanted;
        Problems told_later;
        if (!host.data(kFile, source, changed) || !read_ragdoll_log_settings(source, wanted, told_later) ||
            !wanted.enabled || !wanted.every_step)
            return;
        find({{"physics_island.body_count", 4, &step_at_.body_count},
              {"physics_island.joint_count", 4, &step_at_.joint_count},
              {"physics_island.contact_count", 4, &step_at_.contact_count},
              {"physics_island.bodies", 8, &step_at_.bodies},
              {"physics_island.joints", 8, &step_at_.joints},
              {"physics_island.erp", 4, &step_at_.erp},
              {"physics_island.cfm", 4, &step_at_.cfm},
              {"physics_island.length", 4, &step_at_.length},
              {"physics_island.gravity", 12, &step_at_.gravity},
              {"physics_island.rounds", 4, &step_at_.rounds},
              {"physics_body.tunnel", 4, &step_at_.tunnel},
              {"physics_body.gravity_share", 4, &step_at_.gravity_share},
              {"physics_body.inertia", 48, &step_at_.inertia},
              {"physics_body.force", 12, &step_at_.force},
              {"physics_body.torque", 12, &step_at_.torque},
              {"physics_body.steady_force", 12, &step_at_.steady_force},
              {"physics_body.steady_torque", 12, &step_at_.steady_torque},
              {"physics_body.velocity_before", 12, &step_at_.velocity_before},
              {"physics_body.spin_before", 12, &step_at_.spin_before},
              {"physics_joint.flags", 4, &step_at_.joint_flags},
              {"physics_island.rows", 8, &step_at_.rows},
              {"physics_joint_kind.size", 4, &step_at_.joint_size},
              {"physics_contact.point", 12, &step_at_.point},
              {"physics_contact.normal", 12, &step_at_.normal},
              {"physics_contact.depth", 4, &step_at_.depth},
              {"physics_contact.mode", 4, &step_at_.mode}});
        const Build& build = host.build();
        const Field* const held = build.field("physics_joint.held");
        const Field* const surface = build.field("physics_contact.surface");
        if (!missing.empty() || !held || !surface || !build.size("physics_body", step_at_.body_size) ||
            !build.size("physics_rows", step_at_.rows_size) ||
            !build.value("physics_joint_flag.turned_round", step_at_.turned_round))
        {
            plugin::warn("ragdoll log: no steps, this game build lacks %s",
                         missing.empty() ? "a part of the physics" : missing.c_str());
            return;
        }
        step_at_.held = *held;
        step_at_.surface = *surface;
        if (!host.subscribe("physics_step", reinterpret_cast<void*>(&on_step), reinterpret_cast<void**>(&step_)))
            plugin::warn("ragdoll log: no steps, the step of the physics cannot be watched");
    }

    // On a thread of the physics, once for each group of bodies that touch or hold each other, when the group is solved
    // and before its bodies are moved.
    static void on_step(const void* island)
    {
        if (self_)
        {
            const std::lock_guard<std::mutex> held(self_->own_);
            self_->step(island);
        }
        step_(island);
    }

    static bool on_start(void* ragdoll, void* entity, void* world, const void* force, int force_bone,
                         const void* before, const void* now, void* params, float step)
    {
        const bool made = start_(ragdoll, entity, world, force, force_bone, before, now, params, step);
        if (made && self_)
        {
            const std::lock_guard<std::mutex> held(self_->own_);
            self_->begin(ragdoll, entity, {force ? read<Vec3>(force, 0) : Vec3{}, force_bone});
        }
        return made;
    }

    static void on_update(void* ragdoll, void* object)
    {
        update_(ragdoll, object);
        if (!self_)
            return;
        const std::lock_guard<std::mutex> held(self_->own_);
        ++self_->frames_[ragdoll];
        const double now = read<float>(ragdoll, self_->at_.updated);
        if (self_->log_.due(ragdoll, now))
            self_->log_.sample(ragdoll, now, self_->moments(ragdoll));
        self_->end_if_still(ragdoll);
    }

    static void on_remove(void* ragdoll)
    {
        if (self_)
        {
            const std::lock_guard<std::mutex> held(self_->own_);
            self_->frames_.erase(ragdoll);
            if (self_->log_.known(ragdoll))
                self_->end(ragdoll, self_->still(ragdoll));
        }
        remove_(ragdoll);
    }

    int count(const void* ragdoll) const
    {
        return read<int>(ragdoll, at_.count);
    }

    template <class Value> Value of_part(const void* ragdoll, int part, std::uint32_t at) const
    {
        return read<Value>(ragdoll, at + std::size_t(part) * at_.part_size);
    }

    const void* body_of(const void* ragdoll, int part) const
    {
        const void* const object = of_part<const void*>(ragdoll, part, at_.part_object);
        return object ? read<const void*>(object, at_.body) : nullptr;
    }

    std::int64_t type_of(const void* joint) const
    {
        return read<int>(read<const void*>(joint, at_.kind), at_.type);
    }

    Holder holder(const void* ragdoll, int part) const
    {
        Holder out;
        const void* const joint = of_part<const void*>(ragdoll, part, at_.part_joint);
        if (!joint)
            return out;
        const std::int64_t type = type_of(joint);
        const void* const reference = read<const void*>(joint, at_.reference);
        const void* const moved = read<const void*>(joint, at_.moved);
        if (!reference || !moved)
            return out;
        if (type == at_.hinge_type)
            return {JointKind::hinge, joint, joint, &at_.hinge, 1};
        if (type != at_.ball)
            return out;
        out = {JointKind::ball, joint, nullptr, &at_.motor, 0};
        for (const void* node = read<const void*>(moved, at_.joints); node; node = read<const void*>(node, at_.node_next))
        {
            const void* const other = read<const void*>(node, at_.node_joint);
            if (other && type_of(other) == at_.motor_type && read<const void*>(other, at_.reference) == reference &&
                read<const void*>(other, at_.moved) == moved)
            {
                out.limiter = other;
                out.axes = read<int>(other, at_.motor_count);
                break;
            }
        }
        return out;
    }

    void begin(const void* ragdoll, const void* entity, const RagdollPush& push)
    {
        const void* const header = read<const void*>(entity, at_.header);
        const auto* const bones = header ? read<const char*>(header, at_.bones) : nullptr;
        std::string model;
        if (bones)
            model.assign(bones + at_.model.at, strnlen(bones + at_.model.at, at_.model.size));
        std::vector<RagdollPart> parts(static_cast<std::size_t>(std::max(count(ragdoll), 0)));
        for (int i = 0; i < static_cast<int>(parts.size()); ++i)
        {
            RagdollPart& part = parts[i];
            part.parent = of_part<int>(ragdoll, i, at_.part_parent);
            const int bone = read<int>(ragdoll, at_.part_bone + std::size_t(i) * sizeof(int));
            if (bones && bone >= 0 && bone < read<int>(bones, at_.bone_count))
            {
                const char* const row = bones + read<int>(bones, at_.first_bone) + std::size_t(bone) * at_.bone_size;
                part.bone = row + read<int>(row, at_.bone_name);
            }
            if (const void* const body = body_of(ragdoll, i))
            {
                part.mass = read<float>(body, at_.mass);
                if (step_)
                    members_[body] = {ragdoll, i};
            }
            const Holder held = holder(ragdoll, i);
            part.joint.kind = held.kind;
            if (!held.limiter)
                continue;
            part.joint.rest = turn_of(read<std::array<float, 4>>(held.limiter, held.places->rest),
                                      static_cast<std::size_t>(held.places->rest_w));
            for (int a = 0; a < held.axes; ++a)
            {
                const std::size_t stop = held.places->stops + std::size_t(a) * at_.stop_size;
                part.joint.axes.push_back({read<Vec3>(held.limiter, held.places->axes + std::size_t(a) * at_.axis_size),
                                           read<float>(held.limiter, stop + at_.stop_low),
                                           read<float>(held.limiter, stop + at_.stop_high),
                                           read<float>(held.limiter, stop + at_.stop_force)});
            }
        }
        log_.begin(ragdoll, std::move(model), std::move(parts), push);
    }

    RagdollBody state(const void* body) const
    {
        return {read<Turn>(body, at_.turn), read<Vec3>(body, at_.position), read<Vec3>(body, at_.velocity),
                read<Vec3>(body, at_.spin)};
    }

    std::vector<RagdollMoment> moments(const void* ragdoll) const
    {
        std::vector<RagdollMoment> out(static_cast<std::size_t>(std::max(count(ragdoll), 0)));
        for (int i = 0; i < static_cast<int>(out.size()); ++i)
        {
            RagdollMoment& moment = out[i];
            if (const void* const body = body_of(ragdoll, i))
                moment.body = state(body);
            const Holder held = holder(ragdoll, i);
            if (held.kind == JointKind::none)
                continue;
            moment.ends = {state(read<const void*>(held.joint, at_.reference)),
                           state(read<const void*>(held.joint, at_.moved)),
                           read<Vec3>(held.joint, at_.reference_anchor), read<Vec3>(held.joint, at_.moved_anchor)};
            for (int a = 0; a < held.axes; ++a)
                moment.pushed.push_back(read<int>(
                    held.limiter, held.places->stops + std::size_t(a) * at_.stop_size + at_.stop_state));
        }
        return out;
    }

    bool still(const void* ragdoll) const
    {
        for (int i = 0; i < count(ragdoll); ++i)
            if (const void* const body = body_of(ragdoll, i); body && !(read<std::uint32_t>(body, at_.flags) & at_.asleep))
                return false;
        return true;
    }

    void end_if_still(const void* ragdoll)
    {
        if (log_.known(ragdoll) && still(ragdoll))
            end(ragdoll, true);
    }

    void end(const void* ragdoll, bool rested)
    {
        log_.end(ragdoll, read<float>(ragdoll, at_.updated), moments(ragdoll), rested);
        std::erase_if(members_, [&](const auto& member) { return member.second.ragdoll == ragdoll; });
    }

    // ---- the steps of the physics

    void step(const void* island)
    {
        const int bodies = read<int>(island, step_at_.body_count);
        const void* const* const body = read<const void* const*>(island, step_at_.bodies);
        const float length = read<float>(island, step_at_.length);
        std::set<const void*> met; // the ragdolls of this group
        for (int i = 0; i < bodies; ++i)
            if (const auto member = members_.find(body[i]); member != members_.end())
                met.insert(member->second.ragdoll);
        for (const void* const ragdoll : met)
            if (log_.step_due(ragdoll, length))
                log_.step(ragdoll, step_of(ragdoll, island));
    }

    StepBody step_body(const void* body) const
    {
        StepBody out;
        out.before = {read<Turn>(body, at_.turn), read<Vec3>(body, at_.position),
                      read<Vec3>(body, step_at_.velocity_before), read<Vec3>(body, step_at_.spin_before)};
        out.velocity = read<Vec3>(body, at_.velocity);
        out.spin = read<Vec3>(body, at_.spin);
        out.force = read<Vec3>(body, step_at_.force);
        out.torque = read<Vec3>(body, step_at_.torque);
        out.steady_force = read<Vec3>(body, step_at_.steady_force);
        out.steady_torque = read<Vec3>(body, step_at_.steady_torque);
        out.mass = read<float>(body, at_.mass);
        out.gravity_share = read<float>(body, step_at_.gravity_share);
        out.inertia = read<std::array<float, 12>>(body, step_at_.inertia);
        out.flags = read<std::uint32_t>(body, at_.flags);
        out.tunnel = read<int>(body, step_at_.tunnel);
        return out;
    }

    static std::vector<float> numbers(const void* from, std::uint32_t at, std::uint32_t size)
    {
        const auto* const first = reinterpret_cast<const float*>(static_cast<const char*>(from) + at);
        return {first, first + size / sizeof(float)};
    }

    // How hard every joint and contact of a group held, 1 number for each row it has in the solver.
    std::map<const void*, std::vector<float>> held_in(const void* island) const
    {
        std::map<const void*, std::vector<float>> out;
        const void* const* const joint = read<const void* const*>(island, step_at_.joints);
        const void* const rows = read<const void*>(island, step_at_.rows);
        for (int i = 0; i < read<int>(island, step_at_.joint_count); ++i)
        {
            const auto size = static_cast<std::uint32_t>(
                std::max(read<int>(rows, std::size_t(i) * step_at_.rows_size), 0) * sizeof(float));
            out[joint[i]] = numbers(joint[i], step_at_.held.at, std::min(size, step_at_.held.size));
        }
        return out;
    }

    std::string bytes_of(const void* joint) const
    {
        const int size = read<int>(read<const void*>(joint, at_.kind), step_at_.joint_size);
        return {static_cast<const char*>(joint), static_cast<std::size_t>(std::max(size, 0))};
    }

    RagdollStep step_of(const void* ragdoll, const void* island) const
    {
        RagdollStep out;
        out.clock = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        if (const auto frames = frames_.find(ragdoll); frames != frames_.end())
            out.frames = frames->second;
        out.length = read<float>(island, step_at_.length);
        out.erp = read<float>(island, step_at_.erp);
        out.cfm = read<float>(island, step_at_.cfm);
        out.rounds = read<int>(island, step_at_.rounds);
        out.gravity = read<Vec3>(island, step_at_.gravity);
        const std::map<const void*, std::vector<float>> all_held = held_in(island);
        const auto held_by = [&](const void* joint) {
            const auto found = all_held.find(joint);
            return found == all_held.end() ? std::vector<float>() : found->second;
        };
        const bool first = log_.first_step(ragdoll);
        out.parts.resize(static_cast<std::size_t>(std::max(count(ragdoll), 0)));
        for (int i = 0; i < static_cast<int>(out.parts.size()); ++i)
        {
            StepPart& part = out.parts[i];
            if (const void* const body = body_of(ragdoll, i))
            {
                part.body = step_body(body);
                if (first)
                    part.body_bytes.assign(static_cast<const char*>(body), step_at_.body_size);
            }
            const Holder held = holder(ragdoll, i);
            if (held.kind == JointKind::none)
                continue;
            part.held = held_by(held.joint);
            if (first)
                part.joint_bytes = bytes_of(held.joint);
            if (!held.limiter)
                continue;
            if (held.limiter != held.joint)
            {
                part.limited = held_by(held.limiter);
                if (first)
                    part.limiter_bytes = bytes_of(held.limiter);
            }
            for (int a = 0; a < held.axes; ++a)
            {
                const std::uint32_t stop = held.places->stops + static_cast<std::uint32_t>(a) * at_.stop_size;
                part.pushed.push_back(read<int>(held.limiter, stop + at_.stop_state));
                // The numbers before the state are the limit itself, the state and what follows are this step's.
                part.limits.push_back(numbers(held.limiter, stop, at_.stop_state));
            }
        }
        const int joints = read<int>(island, step_at_.joint_count);
        const void* const* const joint = read<const void* const*>(island, step_at_.joints);
        const auto part_of = [&](const void* body) {
            const auto member = members_.find(body);
            return member != members_.end() && member->second.ragdoll == ragdoll ? member->second.part : -1;
        };
        // The contacts stand behind the joints.
        for (int i = std::max(joints - read<int>(island, step_at_.contact_count), 0); i < joints; ++i)
        {
            const void* const a = read<const void*>(joint[i], at_.reference);
            const void* const b = read<const void*>(joint[i], at_.moved);
            const int first_part = part_of(a), second_part = part_of(b);
            if (first_part < 0 && second_part < 0)
                continue;
            StepContact contact;
            // The normal belongs to the 1st body of the contact.
            contact.part = first_part >= 0 ? first_part : second_part;
            contact.turned_round = ((read<std::uint32_t>(joint[i], step_at_.joint_flags) & step_at_.turned_round) != 0) !=
                                   (first_part < 0);
            const void* const other = first_part >= 0 ? b : a;
            if (first_part >= 0 && second_part >= 0)
            {
                contact.with = StepContact::With::part;
                contact.other_part = second_part;
            }
            else if (other)
            {
                contact.with = StepContact::With::body;
                contact.other = step_body(other);
            }
            contact.at = read<Vec3>(joint[i], step_at_.point);
            contact.normal = read<Vec3>(joint[i], step_at_.normal);
            contact.depth = read<float>(joint[i], step_at_.depth);
            contact.mode = read<std::uint32_t>(joint[i], step_at_.mode);
            contact.surface = numbers(joint[i], step_at_.surface.at, step_at_.surface.size);
            contact.held = held_by(joint[i]);
            out.contacts.push_back(std::move(contact));
        }
        return out;
    }

    // ---- the file: 1 for each start of the game, made with the first body that falls

    void flush()
    {
        const std::string rows = log_.take_rows();
        if (rows.empty())
            return;
        if (!opened_)
            open();
        unsigned long written = 0;
        if (file_ != INVALID_HANDLE_VALUE)
            WriteFile(file_, rows.data(), static_cast<unsigned long>(rows.size()), &written, nullptr);
    }

    void open()
    {
        opened_ = true;
        std::error_code ignored;
        std::filesystem::create_directories(folder_, ignored);
        const std::time_t now = std::chrono::system_clock::to_time_t(std::chrono::system_clock::now());
        std::tm local{};
        localtime_s(&local, &now);
        char stamp[32];
        std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S.jsonl", &local);
        file_ = CreateFileW((folder_ / stamp).c_str(), FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file_ == INVALID_HANDLE_VALUE)
            plugin::warn("ragdoll log: %s cannot be written, error %lu", stamp, GetLastError());
    }

    static inline RagdollLogModule* self_ = nullptr;
    static inline StartFn start_ = nullptr;
    static inline UpdateFn update_ = nullptr;
    static inline RemoveFn remove_ = nullptr;
    static inline StepFn step_ = nullptr;

    std::mutex own_;
    Places at_;
    StepPlaces step_at_;
    std::map<const void*, Member> members_; // the bodies of the ragdolls that are written down
    std::map<const void*, int> frames_;     // drawn of each ragdoll
    RagdollLog log_;
    std::filesystem::path folder_;
    HANDLE file_ = INVALID_HANDLE_VALUE;
    bool opened_ = false, configured_ = false;
};
} // namespace

Module* ragdoll_log_module()
{
    static RagdollLogModule module;
    return &module;
}
} // namespace npci
