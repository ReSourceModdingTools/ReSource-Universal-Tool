// Module `ragdoll_log`: watches every body that falls on this machine, those of the game and the ported ones alike,
// and writes to a file of its own how its joints hold. It only reads. hooks.json lets it run in dev mode only.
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
#include <mutex>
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
        for (const Place& place : std::initializer_list<Place>{
                 {"client_body.header", 8, &at_.header},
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
                 {"physics_stop.state", 4, &at_.stop_state}})
        {
            const Field* const field = build.field(place.name);
            if (field && field->size == place.size)
                *place.at = field->at;
            else
                lacks(place.name);
        }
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

    static bool on_start(void* ragdoll, void* entity, void* world, const void* force, int force_bone,
                         const void* before, const void* now, void* params, float step)
    {
        const bool made = start_(ragdoll, entity, world, force, force_bone, before, now, params, step);
        if (made && self_)
        {
            const std::lock_guard<std::mutex> held(self_->own_);
            self_->begin(ragdoll, entity);
        }
        return made;
    }

    static void on_update(void* ragdoll, void* object)
    {
        update_(ragdoll, object);
        if (!self_)
            return;
        const std::lock_guard<std::mutex> held(self_->own_);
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
            if (self_->log_.known(ragdoll))
                self_->log_.end(ragdoll, read<float>(ragdoll, self_->at_.updated), self_->moments(ragdoll),
                                self_->still(ragdoll));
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

    void begin(const void* ragdoll, const void* entity)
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
                part.mass = read<float>(body, at_.mass);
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
        log_.begin(ragdoll, std::move(model), std::move(parts));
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
            log_.end(ragdoll, read<float>(ragdoll, at_.updated), moments(ragdoll), true);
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

    std::mutex own_;
    Places at_;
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
