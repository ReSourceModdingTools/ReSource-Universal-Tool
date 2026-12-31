// Module `hit_part`: a body is pushed at the part that was hit.
// The server sends the push, the word that the body is a ragdoll now and the part that was hit in 1 message. The client
// uses the first 2 as soon as it has them and the part only when that message is shown, 1 server frame later. By then
// the ragdoll is made and was pushed at part 0, the hip. The game has a flag for fields that are used at once. The part
// gets it here, so the 3 stay together at any frame rate and ping. What is sent is not changed: an explosion has no
// part and still pushes at part 0. Titanfall 2 has the same delay.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "received_field.hpp"

#include <string>

namespace npci
{
namespace
{
class HitPartModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        const Build& build = host.build();
        std::string missing;
        const auto need = [&](bool found, const char* name) {
            if (!found && missing.empty())
                missing = name;
        };
        const auto place = [&](const char* name, std::uint32_t size, std::uint32_t& out) {
            const Field* const field = build.field(name);
            need(field && field->size == size, name);
            if (field)
                out = field->at;
        };
        const auto flag = [&](const char* name, std::uint32_t& out) {
            std::int64_t value = 0;
            need(build.value(name, value) && value > 0, name);
            out = static_cast<std::uint32_t>(value);
        };
        place("received_table.fields", 8, at_.fields);
        place("received_table.count", 4, at_.count);
        place("received_field.name", 8, at_.name);
        place("received_field.flags", 4, at_.flags);
        flag("received_field.used_early", at_.used_early);
        flag("received_field.early_block", at_.early_block);
        std::uint32_t table = 0;
        need(build.global("client_animating_table", table), "client_animating_table");
        if (!missing.empty())
        {
            plugin::warn("hit part: off, this game build lacks %s", missing.c_str());
            return false;
        }
        const auto* const fields = reinterpret_cast<const unsigned char*>(host.image().base + table);
        unsigned char* const part = received_field(fields, at_, "m_nForceBone");
        const unsigned char* const push = received_field(fields, at_, "m_vecForce");
        if (!part || !push)
        {
            plugin::warn("hit part: off, the client does not receive a push and its part");
            return false;
        }
        const std::uint32_t before = received_flags(part, at_);
        if (!arrive_with(part, push, at_))
        {
            plugin::warn("hit part: off, the client does not use the push early");
            return false;
        }
        part_ = part;
        before_ = before;
        return true;
    }

    void unload() override
    {
        if (part_)
            write(part_, at_.flags, before_);
        part_ = nullptr;
    }

  private:
    ReceivedFieldPlaces at_;
    unsigned char* part_ = nullptr;
    std::uint32_t before_ = 0;
};
} // namespace

Module* hit_part_module()
{
    static HitPartModule module;
    return &module;
}
} // namespace npci
