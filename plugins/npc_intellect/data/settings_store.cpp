#include "settings_store.hpp"

#include <cmath>

#include "vendor/rapidjson/stringbuffer.h"
#include "vendor/rapidjson/writer.h"

namespace npci
{
namespace
{
using Allocator = rapidjson::Document::AllocatorType;

void to_json(const Value& value, rapidjson::Value& out, Allocator& allocator)
{
    switch (value.kind)
    {
    case Value::Kind::none:
        out.SetNull();
        break;
    case Value::Kind::boolean:
        out.SetBool(value.boolean);
        break;
    case Value::Kind::number:
        // A whole number stays a whole number, so a key read with integer() still reads.
        if (std::nearbyint(value.number) == value.number && std::fabs(value.number) < 9007199254740992.0)
            out.SetInt64(static_cast<std::int64_t>(value.number));
        else
            out.SetDouble(value.number);
        break;
    case Value::Kind::text:
        out.SetString(value.text.c_str(), static_cast<rapidjson::SizeType>(value.text.size()), allocator);
        break;
    case Value::Kind::vector:
        out.SetArray();
        out.PushBack(value.vector.x, allocator).PushBack(value.vector.y, allocator).PushBack(value.vector.z, allocator);
        break;
    case Value::Kind::entity:
        out.SetUint(value.entity);
        break;
    case Value::Kind::list:
        out.SetArray();
        for (const Value& item : value.list)
        {
            rapidjson::Value child;
            to_json(item, child, allocator);
            out.PushBack(child, allocator);
        }
        break;
    case Value::Kind::table:
        out.SetObject();
        for (const auto& [name, item] : value.table)
        {
            rapidjson::Value key(name.c_str(), static_cast<rapidjson::SizeType>(name.size()), allocator), child;
            to_json(item, child, allocator);
            out.AddMember(key, child, allocator);
        }
        break;
    }
}

Value from_json(const rapidjson::Value& json)
{
    if (json.IsBool())
        return Value::flag(json.GetBool());
    if (json.IsNumber())
        return Value::num(json.GetDouble());
    if (json.IsString())
        return Value::str(std::string_view(json.GetString(), json.GetStringLength()));
    if (json.IsArray())
    {
        Value out = Value::array();
        for (const rapidjson::Value& item : json.GetArray())
            out.add(from_json(item));
        return out;
    }
    if (json.IsObject())
    {
        Value out = Value::object();
        for (const auto& item : json_members(json))
            out.set(std::string_view(item.name.GetString(), item.name.GetStringLength()), from_json(item.value));
        return out;
    }
    return Value{};
}

std::string text_of(const rapidjson::Value& json)
{
    rapidjson::StringBuffer buffer;
    rapidjson::Writer<rapidjson::StringBuffer> writer(buffer);
    json.Accept(writer);
    return std::string(buffer.GetString(), buffer.GetSize());
}

// Number, text and so on: 2 values that a reader of the file would take the same way.
int family(const rapidjson::Value& json)
{
    if (json.IsBool())
        return 1;
    if (json.IsNumber())
        return 2;
    if (json.IsString())
        return 3;
    if (json.IsArray())
        return 4;
    if (json.IsObject())
        return 5;
    return 0;
}

// A JSON pointer as its steps: "/morale/break_curve/0" is morale, break_curve, 0. False when the text is none.
bool steps_of(std::string_view pointer, std::vector<std::string>& out)
{
    if (pointer.empty() || pointer.front() != '/')
        return false;
    std::string step;
    for (std::size_t i = 1; i <= pointer.size(); ++i)
    {
        if (i == pointer.size() || pointer[i] == '/')
        {
            out.push_back(std::move(step));
            step.clear();
        }
        else if (pointer[i] == '~' && i + 1 < pointer.size() && (pointer[i + 1] == '0' || pointer[i + 1] == '1'))
            step += pointer[++i] == '0' ? '~' : '/';
        else
            step += pointer[i];
    }
    return true;
}

// The position a step names in a list. False when the step is not a whole number.
bool index_of(const std::string& step, rapidjson::SizeType& out)
{
    if (step.empty() || step.size() > 9)
        return false;
    rapidjson::SizeType value = 0;
    for (const char c : step)
    {
        if (c < '0' || c > '9')
            return false;
        value = value * 10 + static_cast<rapidjson::SizeType>(c - '0');
    }
    out = value;
    return true;
}

// The value `count` steps down from `json`, null when the way does not exist.
rapidjson::Value* descend(rapidjson::Value& json, const std::vector<std::string>& steps, std::size_t count)
{
    rapidjson::Value* at = &json;
    for (std::size_t i = 0; i < count; ++i)
    {
        const std::string& step = steps[i];
        rapidjson::SizeType index = 0;
        if (at->IsObject())
        {
            const auto found = at->FindMember(
                rapidjson::Value(rapidjson::StringRef(step.c_str(), static_cast<rapidjson::SizeType>(step.size()))));
            if (found == at->MemberEnd())
                return nullptr;
            at = &found->value;
        }
        else if (at->IsArray() && index_of(step, index) && index < at->Size())
            at = &(*at)[index];
        else
            return nullptr;
    }
    return at;
}

// Puts `value` at the place the steps name. The parent must exist; a list takes a new item only at its end.
bool place_value(rapidjson::Value& json, const std::vector<std::string>& steps, rapidjson::Value& value,
                 Allocator& allocator)
{
    if (steps.empty())
        return false;
    if (rapidjson::Value* const existing = descend(json, steps, steps.size()))
    {
        *existing = value;
        return true;
    }
    rapidjson::Value* const parent = descend(json, steps, steps.size() - 1);
    const std::string& last = steps.back();
    rapidjson::SizeType index = 0;
    if (parent && parent->IsObject())
    {
        rapidjson::Value name(last.c_str(), static_cast<rapidjson::SizeType>(last.size()), allocator);
        parent->AddMember(name, value, allocator);
        return true;
    }
    if (parent && parent->IsArray() && index_of(last, index) && index == parent->Size())
    {
        parent->PushBack(value, allocator);
        return true;
    }
    return false;
}

void walk(const rapidjson::Value& json, const std::string& path, Value& out)
{
    if (json.IsObject())
    {
        for (const auto& item : json_members(json))
        {
            // A name is written into a pointer with ~ and / escaped.
            std::string name;
            for (const char c : std::string_view(item.name.GetString(), item.name.GetStringLength()))
                name += c == '~' ? std::string("~0") : c == '/' ? std::string("~1") : std::string(1, c);
            walk(item.value, path + "/" + name, out);
        }
    }
    else if (json.IsArray())
    {
        rapidjson::SizeType index = 0;
        for (const rapidjson::Value& item : json.GetArray())
            walk(item, path + "/" + std::to_string(index++), out);
    }
    else
        out.set(path, from_json(json));
}
} // namespace

std::string SettingsStore::apply(const std::string& file, const std::string& original) const
{
    const auto found = changes_.find(file);
    if (found == changes_.end() || found->second.empty())
        return original;
    rapidjson::Document json;
    std::string error;
    if (!parse_json(original, json, error))
        return original;
    for (const auto& [pointer, text_in] : found->second)
    {
        rapidjson::Document value(&json.GetAllocator());
        value.Parse(text_in.c_str(), text_in.size());
        std::vector<std::string> steps;
        if (!value.HasParseError() && steps_of(pointer, steps))
            place_value(json, steps, value, json.GetAllocator());
    }
    return text_of(json);
}

bool SettingsStore::set(const std::string& file, const std::string& original, std::string_view pointer,
                        const Value& value, std::string& error)
{
    rapidjson::Document json;
    if (!parse_json(apply(file, original), json, error))
        return false;
    const std::string path(pointer);
    std::vector<std::string> steps;
    if (!steps_of(pointer, steps))
    {
        error = "\"" + path + "\" is not a JSON pointer such as /morale/break_curve/0";
        return false;
    }
    auto& list = changes_[file];
    if (value.kind == Value::Kind::none)
    {
        const std::size_t before = list.size();
        for (auto change = list.begin(); change != list.end();)
            change = change->first == path ? list.erase(change) : std::next(change);
        if (list.size() == before)
            error = file + " has no change at " + path;
        return list.size() != before;
    }
    rapidjson::Value wanted;
    to_json(value, wanted, json.GetAllocator());
    if (const rapidjson::Value* const existing = descend(json, steps, steps.size()))
    {
        // The reader of the file expects the kind it finds today.
        if (family(*existing) != family(wanted))
        {
            error = file + " " + path + " holds another kind of value";
            return false;
        }
    }
    else
    {
        // A new key or list item is fine when its parent exists: a new row of a table, a new point of a curve.
        rapidjson::Value probe;
        to_json(value, probe, json.GetAllocator());
        if (!place_value(json, steps, probe, json.GetAllocator()))
        {
            error = file + " has no place " + path;
            return false;
        }
    }
    const std::string text_in = text_of(wanted);
    for (auto& [known, held] : list)
        if (known == path)
        {
            held = text_in;
            return true;
        }
    list.emplace_back(path, text_in);
    return true;
}

bool SettingsStore::reset(const std::string& file)
{
    const auto found = changes_.find(file);
    if (found == changes_.end() || found->second.empty())
        return false;
    changes_.erase(found);
    return true;
}

bool SettingsStore::changed(const std::string& file) const
{
    const auto found = changes_.find(file);
    return found != changes_.end() && !found->second.empty();
}

bool SettingsStore::get(const std::string& text_in, std::string_view pointer, Value& out)
{
    rapidjson::Document json;
    std::string error;
    if (!parse_json(text_in, json, error))
        return false;
    std::vector<std::string> steps;
    const rapidjson::Value* const found = steps_of(pointer, steps) ? descend(json, steps, steps.size()) : nullptr;
    if (!found)
        return false;
    out = from_json(*found);
    return true;
}

Value SettingsStore::leaves(const std::string& text_in)
{
    Value out = Value::object();
    rapidjson::Document json;
    std::string error;
    if (parse_json(text_in, json, error))
        walk(json, "", out);
    return out;
}
} // namespace npci
