#pragma once
#include "foundation/rb_entity_schema_s3.hpp"
#include "foundation/rb_profile.hpp"
#include <algorithm>
#include <string>
#include <vector>
#include <utility>

namespace rsr::map::gameplay_keys
{
// Native datamaps omit manual KeyValue dispatch. Keep the two sources separate
// from preset-only fields, which are not evidence of native interpretation.
inline std::vector<std::string> catalog(std::string_view cls)
{
    std::vector<std::string> keys;
    auto add = [&](std::string_view key) {
        if (key != "classname" && std::find(keys.begin(), keys.end(), key) == keys.end())
            keys.emplace_back(key);
    };
    if (auto schema = rb_find_entity_s3(cls))
        for (const auto &field : schema->fields)
            if (field.is_key())
                add(field.name);
    for (auto key : rb_entity_special_keys_s3())
        add(key);
    // Keys handled outside the datamap and preset-only fields: foundation/profiles/rebuild/gameplay-presets.json "manual_keys".
    if (const auto *rows = rb_profile::member(rb_profile_json("rebuild/gameplay-presets.json"), "manual_keys");
        rows && rows->IsArray())
        for (const auto &row : rows->GetArray())
        {
            const auto in = rb_profile::strings(rb_profile::member(&row, "classes")),
                       out = rb_profile::strings(rb_profile::member(&row, "classes_not"));
            const bool listed = std::find(in.begin(), in.end(), cls) != in.end(),
                       excluded = std::find(out.begin(), out.end(), cls) != out.end();
            if ((in.empty() ? !out.empty() && !excluded : listed))
                for (const auto &key : rb_profile::strings(rb_profile::member(&row, "keys")))
                    add(key);
        }
    std::sort(keys.begin(), keys.end());
    return keys;
}
}
