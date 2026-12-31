#include "outfit_script.hpp"

#include <utility>

#include "../knowledge/script_entries.hpp"

namespace npci
{
void register_outfit(Registry& registry, OutfitBook& book, AssignRole assign, AssignRole wear, ModelOf model,
                     KeepBody keep, Problems* problems)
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

    entries.command("keep_body",
                    "A soldier whose body was chosen for him keeps it, also where bodies of his class replace it. Call "
                    "it right after he spawned",
                    {soldier}, Kind::none, [keep = std::move(keep)](const Value& args, Value&, std::string& error) {
                        return keep(args.entity_or("soldier", kNoHandle), error);
                    });
    entries.command("wear_skin", "Gives an NPC a skin of its model by name. Empty: the first one",
                    {soldier, needs("skin", Kind::text, {})}, Kind::none,
                    [wear = std::move(wear)](const Value& args, Value&, std::string& error) {
                        return wear(args.entity_or("soldier", kNoHandle), std::string(args.text_or("skin", "")), error);
                    });
    entries.query("skins", "The row of skins in outfit.json for an NPC: its id and the share of each skin by name",
                  {soldier}, Kind::table, [read, model = std::move(model)](const Value& args, Value& out, std::string&) {
                      out = Value::object();
                      const SkinRow* const row = read->skins_of(model(args.entity_or("soldier", kNoHandle)));
                      if (!row)
                          return true;
                      Value shares = Value::object();
                      for (const auto& [skin, share] : row->shares)
                          shares.set(skin, Value::num(share));
                      out.set("id", Value::str(row->id)).set("shares", std::move(shares));
                      return true;
                  });
    entries.command("skin_share", "How many of those who come next wear a skin, against the other shares of its row",
                    {needs("row", Kind::text, "row of skins in outfit.json"), needs("skin", Kind::text, {}),
                     needs("share", Kind::number, "0: nobody")},
                    Kind::none, [write = &book](const Value& args, Value&, std::string& error) {
                        if (write->set_skin_share(args.text_or("row", ""), args.text_or("skin", ""),
                                                  args.number_or("share", 0)))
                            return true;
                        error = "outfit.json has no such skin, or the share is below 0";
                        return false;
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
