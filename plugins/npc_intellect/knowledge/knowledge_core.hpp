// knowledge.json as a whole. Engine-free.
#pragma once

#include <string_view>

#include "memory_core.hpp"
#include "observation_core.hpp"
#include "player_model.hpp"
#include "propagation_core.hpp"
#include "search_core.hpp"

namespace npci
{
struct KnowledgeSettings
{
    MemorySettings memory;
    PropagationSettings propagation;
    SearchSettings search;
    ObservationSettings observations;
    ResourceSettings resources;
    AwarenessSettings awareness;
    HabitSettings habits;
    ThreatSettings threat;
    PredictionSettings prediction;
    TacticSettings tactics;
    ChallengeSettings challenge;
    PersistenceSettings persistence;
    RelevanceSettings relevance;
    DangerSettings dangers;
};

// False when the file cannot be used; `out` is then left alone.
bool read_knowledge_settings(std::string_view text, KnowledgeSettings& out, Problems& problems);
} // namespace npci
