// What a soldier has heard of the orders his squad gives. With comms at work an order is said or signalled first, and
// he takes it up only when it reached him. Engine-free: it lives on the events of the squad and of comms alone.
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/types.hpp"

namespace npci
{
// An order the squad holds for 1 soldier.
struct CalledOrder
{
    Handle who = kNoHandle;
    std::uint64_t id = 0;
    SquadId squad = kNoSquad;
    Handle issuer = kNoHandle;
    double issued = 0;
    std::string kind; // as his own planner calls it
    std::string plan;
    std::string step;
    std::string role;
};

enum class OrderVerdict : std::uint8_t
{
    take,
    waits, // it is still being said, or on its way
    lost   // the message did not arrive
};

const char* verdict_name(OrderVerdict verdict);

class OrderEars
{
  public:
    struct Waiting
    {
        CalledOrder order;
        OrderVerdict verdict = OrderVerdict::waits;
    };

    // Every event of the bus.
    void hear(const Event& event);
    // The kind of message that carries this order, empty when nobody announced it.
    std::string carrier(const CalledOrder& order) const;
    // `voiced`: comms is at work and has a row for the message. What waits is remembered until it is taken.
    // `changed`: the answer differs from the last one for this order.
    OrderVerdict judge(const CalledOrder& order, bool voiced, bool& changed);
    // The squad wants nothing of him any more, or nothing new.
    void settle(Handle who);
    const Waiting* waiting(Handle who) const;
    // The order he waits for counts as heard. False when he waits for none.
    bool let_through(Handle who);
    void forget(Handle who);
    void clear();

  private:
    struct Said
    {
        std::string of;
        std::string plan;
        std::string step;
        std::string role;
        SquadId squad = kNoSquad;
        Handle speaker = kNoHandle;
        double time = 0; // the last time
    };
    struct Active
    {
        std::uint64_t id = 0;
        std::string kind; // the message that said it
    };

    static Said said_of(const Event& event, std::string_view of);
    static void remember(std::vector<Said>& list, Said said);
    std::string known_kind(const CalledOrder& order) const;
    static const Said* find(const std::vector<Said>& list, const CalledOrder& order, std::string_view kind);

    std::map<SquadId, std::vector<Said>> announced_;
    std::map<SquadId, std::vector<Said>> lost_;
    std::map<Handle, std::vector<Said>> obeyed_;
    std::map<Handle, Active> active_;
    std::map<Handle, Waiting> waiting_;
    std::map<Handle, std::uint64_t> passed_; // let through without having been heard
};
} // namespace npci
