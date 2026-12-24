#include "ordnance_core.hpp"

#include "../knowledge/script_entries.hpp"

namespace npci
{
namespace
{
OrdnanceUse use_in(const Value& args)
{
    OrdnanceUse use;
    use.npc = args.entity_or("soldier", kNoHandle);
    use.purpose = std::string(args.text_or("purpose", ""));
    use.at = args.vector_or("at", {});
    use.target = args.entity_or("target", kNoHandle);
    return use;
}
} // namespace

void register_ordnance(Registry& registry, OrdnanceCore& core, Problems* problems)
{
    using Kind = Value::Kind;
    ScriptEntries entries(registry, "ordnance", problems);
    const auto needs = &ScriptEntries::needs;
    const auto takes = &ScriptEntries::takes;
    const Param soldier = needs("soldier", Kind::entity, {});
    const std::vector<Param> use = {soldier, needs("purpose", Kind::text, "row of purposes in ordnance.json"),
                                    needs("at", Kind::vector, "where it is to land"),
                                    takes("target", Kind::entity, "whom it is for")};
    OrdnanceCore* const to = &core;

    entries.query("kinds", "What a soldier can throw or set off in this level", {soldier}, Kind::list,
                  [to](const Value& args, Value& out, std::string&) {
                      out = Value::array();
                      for (const std::string& kind : to->kinds(args.entity_or("soldier", kNoHandle)))
                          out.add(Value::str(kind));
                      return true;
                  });
    entries.property(
        "supply", "Grenades a soldier still has, -1: without end", Scope::soldier, Kind::number,
        [to](std::uint64_t who, Value& out, std::string&) {
            out = Value::num(to->supply(static_cast<Handle>(who)));
            return true;
        },
        [to](std::uint64_t who, const Value& in, std::string& error) {
            if (!(in.number >= 0))
            {
                error = "0 or more";
                return false;
            }
            if (to->settings().supply.most < 0)
            {
                error = "ordnance.json gives them grenades without end";
                return false;
            }
            to->set_supply(static_cast<Handle>(who), static_cast<int>(in.number));
            return true;
        });
    entries.query("ready", "Whether he has a grenade left and no pause runs",
                  {soldier, takes("purpose", Kind::text, "row of purposes in ordnance.json, missing: any grenade")},
                  Kind::boolean, [to](const Value& args, Value& out, std::string&) {
                      std::string why;
                      out = Value::flag(to->ready(args.entity_or("soldier", kNoHandle),
                                                  std::string(args.text_or("purpose", "")), why));
                      return true;
                  });
    entries.query("can",
                  "The kind he would use, empty when he cannot. A new place needs some ticks to be worked out: ask "
                  "again",
                  use, Kind::text, [to](const Value& args, Value& out, std::string&) {
                      std::string kind;
                      out = Value::str(to->can(use_in(args), kind) ? kind : std::string());
                      return true;
                  });
    entries.command("use", "Lets a soldier throw or set off what fits the purpose", use, Kind::none,
                    [to](const Value& args, Value&, std::string& error) { return to->use(use_in(args), error); });

    const Param kind = needs("kind", Kind::text, "row of kinds in ordnance.json");
    const Param purpose = needs("purpose", Kind::text, "row of purposes in ordnance.json");
    const Param effect = needs("effect", Kind::text, "the first effect of the kind");
    const Param radius = needs("radius", Kind::number, "of the effect");
    const Param seconds = needs("seconds", Kind::number, "how long the effect lasts");
    entries.event("ordnance.thrown", "The source throws. The position is where it will go off",
                  {kind, purpose, needs("seconds", Kind::number, "until it goes off")});
    entries.event("ordnance.held_back", "The source was stopped before it left his hand", {kind, purpose});
    entries.event("ordnance.burst", "What the source threw goes off", {kind, purpose, effect, radius, seconds});
    entries.event("ordnance.smoke", "Smoke hides what is behind the position",
                  {kind, purpose, effect, radius, seconds});
    entries.event("ordnance.scan", "The source looks once for his squad, through walls: whoever is there now is known",
                  {kind, purpose, effect, radius, seconds,
                   takes("cone", Kind::number, "degrees the look is wide, missing: all around"),
                   takes("dir_x", Kind::number, "where the cone opens to"), takes("dir_y", Kind::number, ""),
                   takes("dir_z", Kind::number, "")});
}
} // namespace npci
