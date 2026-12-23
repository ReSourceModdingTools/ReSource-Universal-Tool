#pragma once
#include "formats/map_entity_io.hpp"
#include "formats/map_entity_output.hpp"
#include "foundation/map_data_profile.hpp"
#include <algorithm>
#include <vector>

namespace rsr::map::entity_io
{
// Partition routing for entities without a declared source comes from
// foundation/profiles/rebuild/entity-partitions.json (stock .ent census policy).
struct PartitionProfile
{
    struct Rule
    {
        data_profile::ClassMatch match;
        bool script{};
        std::size_t partition{};
    };
    std::vector<Rule> rules;
    data_profile::ClassMatch compile_only; // bake/compile inputs never emitted at runtime
    data_profile::ClassMatch static_props; // baked into the sprp dictionary
    std::size_t audio{}, fallback{};
    bool loaded{};
};
inline const PartitionProfile &partition_profile()
{
    static const PartitionProfile profile = [] {
        PartitionProfile out;
        const auto &names = entity_output::names;
        auto index = [&](const rapidjson::Value &v, std::size_t &at) {
            if (!v.IsString())
                return false;
            const auto it = std::find(names.begin(), names.end(), std::string_view(v.GetString(), v.GetStringLength()));
            if (it == names.end())
                return false;
            at = std::size_t(it - names.begin());
            return true;
        };
        rapidjson::Document doc;
        if (!data_profile::load("rebuild/entity-partitions.json", "resource-entity-partitions-v1", doc))
            return out;
        if (!doc.HasMember("audioPartition") || !index(doc["audioPartition"], out.audio))
            return out;
        if (!doc.HasMember("fallback") || !index(doc["fallback"], out.fallback))
            return out;
        if (doc.HasMember("compileOnly") && doc["compileOnly"].IsObject())
            out.compile_only = data_profile::class_match(doc["compileOnly"]);
        if (doc.HasMember("staticProps") && doc["staticProps"].IsObject())
            out.static_props = data_profile::class_match(doc["staticProps"]);
        if (!doc.HasMember("rules") || !doc["rules"].IsArray())
            return out;
        for (const auto &r : doc["rules"].GetArray())
        {
            PartitionProfile::Rule rule;
            if (!r.IsObject() || !r.HasMember("partition") || !index(r["partition"], rule.partition))
                return out;
            rule.match = data_profile::class_match(r);
            rule.script = r.HasMember("scriptClasses") && r["scriptClasses"].IsBool() && r["scriptClasses"].GetBool();
            out.rules.push_back(std::move(rule));
        }
        out.loaded = true;
        return out;
    }();
    return profile;
}
// Index into entity_output::names. Without the profile every entity goes to
// the main lump; the container emitter refuses to compile in that state.
inline int partition(std::string_view name)
{
    const auto &p = partition_profile();
    if (!p.loaded)
        return int(entity_output::names.size() - 1);
    if (find_audio_entity(name))
        return int(p.audio);
    for (const auto &rule : p.rules)
        if (rule.match(name) || (rule.script && script_class(name)))
            return int(rule.partition);
    return int(p.fallback);
}
}
