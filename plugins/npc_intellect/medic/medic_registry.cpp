// What the medic module offers to script. Engine-free: called by the glue and the tests.
#include "../knowledge/script_entries.hpp"
#include "medic_core.hpp"

namespace npci
{
void register_medic(Registry& registry, MedicCore& core, Problems* problems)
{
    using Kind = Value::Kind;
    using S = ScriptEntries;
    ScriptEntries add(registry, "medic", problems);
    add.read_only(
        "act", "The act with the wounded or the dead he takes part in now, a row of medic.json. Empty for none.",
        Scope::soldier, Kind::text,
        [&core](std::uint64_t who, Value& out, std::string&) {
            out = Value::str(core.act_of(static_cast<Handle>(who)));
            return true;
        },
        "acts begin by the rows of medic.json");
    add.query("coverage",
              "Every clip of medic.json with its act, stage and part, how often it was shown in this level, and the "
              "reason when it was not.",
              {}, Kind::list, [&core](const Value&, Value& out, std::string&) {
                  out = Value::array();
                  for (const ClipReport& item : core.coverage())
                  {
                      Value row = Value::object();
                      row.set("clip", Value::str(item.clip)).set("act", Value::str(item.act));
                      row.set("stage", Value::str(item.stage)).set("part", Value::str(item.part));
                      row.set("shown", Value::num(item.shown)).set("reason", Value::str(item.reason));
                      out.add(std::move(row));
                  }
                  return true;
              });
    add.event("medic.act", "An act with the wounded or the dead began, went on or ended.",
              {S::needs("source", Kind::entity, "the first who does something"),
               S::needs("subject", Kind::entity, "who it is about"), S::needs("position", Kind::vector),
               S::needs("act", Kind::text), S::needs("stage", Kind::text),
               S::needs("phase", Kind::text, "begin, stage, end or broken, or failed: nothing could be done with a man who is down"),
               S::takes("reason", Kind::text, "why it failed")});
}
} // namespace npci
