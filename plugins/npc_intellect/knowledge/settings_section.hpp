// Reads the objects of a settings file whose members are all required: a missing or impossible value is named, a
// mistyped key is named, and the caller keeps its previous settings when a value was missing. Engine-free.
#pragma once

#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../data/settings_json.hpp"

namespace npci
{
// What came up while 1 file was read. An error makes the file unusable, a note does not.
struct SettingsReport
{
    Problems errors;
    Problems notes;

    // Hands both lists to the caller. True when the file can be used.
    bool finish(Problems& problems) const
    {
        problems.insert(problems.end(), errors.begin(), errors.end());
        problems.insert(problems.end(), notes.begin(), notes.end());
        return errors.empty();
    }
};

class SettingsSection
{
  public:
    static constexpr double kUnbounded = std::numeric_limits<double>::infinity();

    // `object` may be null: that is reported once and every value keeps what it had.
    SettingsSection(const Json* object, std::string where, SettingsReport& report)
        : object_(object && object->IsObject() ? object : nullptr), where_(std::move(where)), report_(report)
    {
        if (!object_)
            report_.errors.push_back(where_ + " is missing or not an object");
    }
    SettingsSection(const SettingsSection&) = delete;
    SettingsSection& operator=(const SettingsSection&) = delete;
    ~SettingsSection()
    {
        if (object_)
            report_unknown_keys(*object_, known_, where_, report_.notes);
    }

    const Json* object() const
    {
        return object_;
    }

    void number(const char* name, double& out, double low = 0, double high = kUnbounded)
    {
        known_.push_back(name);
        if (!object_)
            return;
        double value = 0;
        if (!real(*object_, name, value))
            report_.errors.push_back(where_ + " needs the number " + name);
        else if (!(value >= low && value <= high))
            report_.errors.push_back(where_ + " has a value out of range for " + name);
        else
            out = value;
    }
    void share(const char* name, double& out)
    {
        number(name, out, 0, 1);
    }
    // 0 to 100 in the file, 0 to 1 in the code.
    void points(const char* name, double& out)
    {
        double value = out * 100;
        number(name, value, 0, 100);
        out = value / 100;
    }
    // For times and distances that make no sense at 0, and for everything something is divided by.
    void positive(const char* name, double& out)
    {
        number(name, out, std::numeric_limits<double>::min());
    }
    void toggle(const char* name, bool& out)
    {
        known_.push_back(name);
        if (object_ && !flag(*object_, name, out))
            report_.errors.push_back(where_ + " needs true or false for " + name);
    }
    // A text that may be left out.
    void words(const char* name, std::string& out)
    {
        known_.push_back(name);
        if (object_)
            text(*object_, name, out);
    }
    // A nested object or list the caller reads itself. Null when it is missing.
    const Json* nested(const char* name)
    {
        known_.push_back(name);
        return object_ ? member(*object_, name) : nullptr;
    }

  private:
    const Json* object_;
    std::string where_;
    SettingsReport& report_;
    std::vector<std::string_view> known_;
};
} // namespace npci
