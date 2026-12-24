#include "planner_orders.hpp"

#include <utility>

namespace npci
{
namespace
{
constexpr std::string_view kOrderKind = "order.";

bool is_order(std::string_view kind)
{
    return kind.size() > kOrderKind.size() && kind.substr(0, kOrderKind.size()) == kOrderKind;
}

// What only 1 side names cannot tell 2 orders apart.
bool agree(std::string_view one, std::string_view other)
{
    return one.empty() || other.empty() || one == other;
}
} // namespace

const char* verdict_name(OrderVerdict verdict)
{
    switch (verdict)
    {
    case OrderVerdict::take:
        return "take";
    case OrderVerdict::waits:
        return "waits";
    case OrderVerdict::lost:
        return "lost";
    }
    return "";
}

OrderEars::Said OrderEars::said_of(const Event& event, std::string_view of)
{
    Said out;
    out.of = std::string(of);
    out.plan = std::string(event.text("plan"));
    out.step = std::string(event.text("step"));
    out.role = std::string(event.text("role"));
    out.squad = event.squad;
    out.speaker = event.source;
    out.time = event.time;
    return out;
}

void OrderEars::remember(std::vector<Said>& list, Said said)
{
    // 1 entry per message of the plan library, so the list does not grow with time.
    for (Said& known : list)
        if (known.of == said.of && known.plan == said.plan && known.step == said.step && known.role == said.role &&
            known.squad == said.squad)
        {
            known = std::move(said);
            return;
        }
    list.push_back(std::move(said));
}

void OrderEars::hear(const Event& event)
{
    if (is_order(event.kind))
        return remember(announced_[event.squad], said_of(event, event.kind));
    if (event.kind == "squad.order_active")
    {
        const std::string_view verb = event.text("verb");
        if (event.source != kNoHandle && !verb.empty())
            active_[event.source] = {static_cast<std::uint64_t>(event.number("id")),
                                     std::string(kOrderKind) + std::string(verb)};
        return;
    }
    const std::string_view of = event.text("of");
    if (!is_order(of))
        return;
    if (event.kind == "comm.obey" && event.subject != kNoHandle)
        remember(obeyed_[event.subject], said_of(event, of));
    else if (event.kind == "comm.lost")
        remember(lost_[event.squad], said_of(event, of));
}

std::string OrderEars::known_kind(const CalledOrder& order) const
{
    const auto active = active_.find(order.who);
    return active != active_.end() && active->second.id == order.id ? active->second.kind : std::string();
}

const OrderEars::Said* OrderEars::find(const std::vector<Said>& list, const CalledOrder& order, std::string_view kind)
{
    for (const Said& said : list)
        if (said.time >= order.issued && said.squad == order.squad && agree(said.of, kind) &&
            agree(said.plan, order.plan) && agree(said.step, order.step) && agree(said.role, order.role))
            return &said;
    return nullptr;
}

std::string OrderEars::carrier(const CalledOrder& order) const
{
    const auto list = announced_.find(order.squad);
    const Said* const said = list == announced_.end() ? nullptr : find(list->second, order, known_kind(order));
    // Nobody has to tell a soldier what he says himself.
    return said && said->speaker != kNoHandle && said->speaker != order.who ? said->of : std::string();
}

OrderVerdict OrderEars::judge(const CalledOrder& order, bool voiced, bool& changed)
{
    changed = false;
    const std::string kind = known_kind(order);
    const auto heard = obeyed_.find(order.who);
    const auto passed = passed_.find(order.who);
    if (!voiced || order.issuer == order.who || (passed != passed_.end() && passed->second == order.id) ||
        (heard != obeyed_.end() && find(heard->second, order, kind)))
    {
        settle(order.who);
        return OrderVerdict::take;
    }
    const auto gone = lost_.find(order.squad);
    const OrderVerdict verdict = gone != lost_.end() && find(gone->second, order, kind) ? OrderVerdict::lost
                                                                                       : OrderVerdict::waits;
    const auto before = waiting_.find(order.who);
    changed = before == waiting_.end() || before->second.order.id != order.id || before->second.verdict != verdict;
    waiting_[order.who] = {order, verdict};
    return verdict;
}

void OrderEars::settle(Handle who)
{
    waiting_.erase(who);
}

const OrderEars::Waiting* OrderEars::waiting(Handle who) const
{
    const auto found = waiting_.find(who);
    return found == waiting_.end() ? nullptr : &found->second;
}

bool OrderEars::let_through(Handle who)
{
    const Waiting* const held = waiting(who);
    if (!held)
        return false;
    passed_[who] = held->order.id;
    return true;
}

void OrderEars::forget(Handle who)
{
    obeyed_.erase(who);
    active_.erase(who);
    waiting_.erase(who);
    passed_.erase(who);
}

void OrderEars::clear()
{
    announced_.clear();
    lost_.clear();
    obeyed_.clear();
    active_.clear();
    waiting_.clear();
    passed_.clear();
}
} // namespace npci
