#include "outfit_script.hpp"

#include <utility>

#include "../knowledge/script_entries.hpp"

namespace npci
{
void register_outfit(Registry& registry, OutfitBook& book, AssignRole assign, Problems* problems)
{
    using Kind = Value::Kind;
    ScriptEntries entries(registry, "outfit", problems);
    const auto needs = &ScriptEntries::needs;
    const auto takes = &ScriptEntries::takes;
    const Param soldier = needs("soldier", Kind::entity, {});
    const OutfitBook* const read = &book;

    entries.query("of", "A soldier's role, weapon, seniority and own traits. An empty table when he has no outfit",
                  {soldier}, Kind::table, [read](const Value& args, Value& out, std::string&) {
                      out = Value::object();
                      Outfit outfit;
                      if (!read->of(args.entity_or("soldier", kNoHandle), outfit))
                          return true;
                      Value traits = Value::object();
                      for (const auto& [name, value] : outfit.traits)
                          traits.set(name, Value::num(value));
                      out.set("role", Value::str(outfit.role))
                          .set("weapon", Value::str(outfit.weapon))
                          .set("second_weapon", Value::str(outfit.second_weapon))
                          .set("label", Value::str(outfit.label))
                          .set("seniority", Value::num(outfit.seniority))
                          .set("traits", std::move(traits));
                      return true;
                  });
    entries.query("trait", "A trait as it is now, with what others near him and effects make of it",
                  {soldier, needs("name", Kind::text, {}), takes("fallback", Kind::number, "when he has none")},
                  Kind::number, [read](const Value& args, Value& out, std::string&) {
                      out = Value::num(read->trait(args.entity_or("soldier", kNoHandle), args.text_or("name", ""),
                                                   args.number_or("fallback", 0)));
                      return true;
                  });
    entries.query("can", "Whether his role has an ability", {soldier, needs("ability", Kind::text, {})}, Kind::boolean,
                  [read](const Value& args, Value& out, std::string&) {
                      out = Value::flag(read->ability(args.entity_or("soldier", kNoHandle),
                                                      args.text_or("ability", "")) != nullptr);
                      return true;
                  });
    entries.query("ability", "The number of an ability of his role",
                  {soldier, needs("ability", Kind::text, {}), takes("fallback", Kind::number, "when he has it not")},
                  Kind::number, [read](const Value& args, Value& out, std::string&) {
                      const double* const value =
                          read->ability(args.entity_or("soldier", kNoHandle), args.text_or("ability", ""));
                      out = Value::num(value ? *value : args.number_or("fallback", 0));
                      return true;
                  });
    entries.command("assign", "Gives a soldier a role of outfit.json with everything that belongs to it",
                    {soldier, needs("role", Kind::text, {})}, Kind::none,
                    [assign = std::move(assign)](const Value& args, Value&, std::string& error) {
                        return assign(args.entity_or("soldier", kNoHandle), std::string(args.text_or("role", "")),
                                      error);
                    });

    entries.event("outfit.assigned", "A soldier got his outfit",
                  {needs("role", Kind::text, {}), takes("weapon", Kind::text, "empty: his own"),
                   takes("second_weapon", Kind::text, "on his back, empty: none"),
                   takes("label", Kind::text, "row of experience in outfit.json"),
                   needs("seniority", Kind::number, "0 to 1")});
    entries.event("soldier.stimmed", "The source gave the subject a stim",
                  {needs("effect", Kind::text, "row of effects in outfit.json"), needs("seconds", Kind::number, {})});
}
} // namespace npci
