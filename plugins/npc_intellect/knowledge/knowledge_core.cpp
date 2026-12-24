#include "knowledge_core.hpp"

#include <algorithm>
#include <string>
#include <utility>

namespace npci
{
bool read_knowledge_settings(std::string_view text, KnowledgeSettings& out, Problems& problems)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text, json, error))
    {
        problems.push_back("knowledge: " + error);
        return false;
    }
    SettingsReport report;
    KnowledgeSettings next;
    {
        SettingsSection file(&json, "knowledge", report);
        std::string format;
        file.words("format", format);
        read_memory_settings(file.nested("memory"), next.memory, report);
        read_propagation_settings(file.nested("propagation"), next.propagation, report);
        read_search_settings(file.nested("search"), next.search, report);
        read_observation_settings(file.nested("observations"), next.observations, report);
        read_resource_settings(file.nested("resources"), next.resources, report);
        read_awareness_settings(file.nested("awareness"), next.awareness, report);
        read_habit_settings(file.nested("habits"), next.habits, report);
        read_threat_settings(file.nested("threat"), next.threat, report);
        read_prediction_settings(file.nested("prediction"), next.prediction, report);
        read_tactic_settings(file.nested("tactics"), next.tactics, report);
        read_challenge_settings(file.nested("challenge"), next.challenge, report);
        read_persistence_settings(file.nested("persistence"), next.persistence, report);
        read_relevance_settings(file.nested("relevance"), next.relevance, report);
        read_danger_settings(file.nested("dangers"), next.dangers, report);
        read_vulnerability_settings(file.nested("vulnerabilities"), next.vulnerabilities, report);
        read_disorientation_settings(file.nested("disorientation"), next.disorientation, report);
        read_damage_kind_settings(file.nested("damage_kinds"), next.damage_kinds, report);
        read_body_parts(file.nested("body_parts"), next.body_parts, report);
        read_discovery_settings(file.nested("discovery"), next.discovery, report);
        const auto observed = [&](const std::string& where, std::string_view what) {
            if (!what.empty() && !next.observations.rows.contains(what))
                report.errors.push_back(where + ": there is no row " + std::string(what) + " in observations");
        };
        for (const VulnerabilityRow& row : next.vulnerabilities.rows)
        {
            const std::string where = "vulnerabilities.rows." + row.id;
            observed(where, observation_of_fact(row.from.fact));
            observed(where, observation_of_fact(row.lasts_fact));
            for (const OpponentTest& test : row.also)
                observed(where, observation_of_fact(test.fact));
        }
        for (const ShakeRow& row : next.disorientation.rows)
        {
            const std::string where = "disorientation.rows." + row.id;
            observed(where, row.observed);
            const std::vector<DamageKindRow>& kinds = next.damage_kinds.rows;
            if (row.from == ShakeCause::hurt &&
                std::none_of(kinds.begin(), kinds.end(), [&](const auto& kind) { return kind.id == row.kind; }))
                report.errors.push_back(where + ": there is no row " + row.kind + " in damage_kinds");
        }
        for (const auto& [kind, what] : next.dangers.observed)
            if (!next.observations.rows.contains(what))
                report.errors.push_back("dangers.observed." + kind + ": there is no row " + what + " in observations");
        for (const auto& [name, row] : next.observations.rows)
            if (!row.trait.empty() && !next.threat.traits.contains(row.trait))
                report.errors.push_back("observations.rows." + name + ": trait is not one of threat.traits");
    }
    if (!report.finish(problems))
        return false;
    out = std::move(next);
    return true;
}
} // namespace npci
