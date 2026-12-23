#pragma once
#include "foundation/rb_entity_schema_s3.hpp"
#include <set>

namespace rsr::map::entity_io
{
// Document parsing can see outputs before classname. Use the union here,
// and the owning datamap for authoring and diagnostics.
inline bool native_output(std::string_view key)
{
    static const auto events = [] {
        std::set<std::string_view> result;
        for (const auto &cls : rb_entity_schema_s3())
            for (const auto &field : cls.fields)
                if (field.is_output())
                    result.insert(field.name);
        return result;
    }();
    return events.contains(key);
}

inline bool has_port(const S3EntityClass &cls, std::string_view name, bool output)
{
    for (const auto &field : cls.fields)
        if ((output ? field.is_output() : field.is_input()) && field.name == name)
            return true;
    return false;
}
}
