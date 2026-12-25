// Gives the row of fairness.json that is in force to the scripts, once in each level and whenever it changes.
#include "../core/module.hpp"
#include "../plugin.hpp"
#include "../script_bridge/script_bridge_api.hpp"
#include "fairness_core.hpp"

namespace npci
{
namespace
{
constexpr const char* kFile = "fairness.json";

class FairnessModule final : public Module
{
  public:
    bool load(Host& host) override
    {
        if (host.ticks())
            return true;
        plugin::warn("fairness: this game build gives no server tick");
        return false;
    }

    void configure(Host& host) override
    {
        std::string source;
        bool changed = false;
        if (!host.data(kFile, source, changed) || !changed)
            return;
        FairnessSettings next;
        Problems problems;
        const bool good = read_fairness_settings(source, next, problems);
        for (const std::string& problem : problems)
            plugin::warn("%s: %s", kFile, problem.c_str());
        if (good)
            core_.configure(std::move(next));
    }

    void level_start(Host&) override { core_.level_start(); }

    void tick(Host& host, double) override
    {
        const FairnessRow* const row = core_.wanted();
        if (!row)
            return;
        auto* const script = service_of<ScriptBridge>(host, "script_bridge");
        if (!script || !script->ready())
            return;
        const std::string& task = core_.settings().task;
        ScriptValue result;
        std::string used;
        if (!task.empty() && (!script->can_run(task) ||
                              script->run(task, fairness_facts(*row), &result, &used) != ScriptStatus::done))
            plugin::log("fairness: the loaded scripts cannot run %s", task.c_str());
        core_.given(*row);
    }

  private:
    FairnessCore core_;
};
} // namespace

Module* fairness_module()
{
    static FairnessModule module;
    return &module;
}
} // namespace npci
