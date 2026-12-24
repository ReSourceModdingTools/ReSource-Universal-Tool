// Changes script makes to the plugin's data files, kept for the session and laid over the text of each file,
// so every key of every file can be read and written by file name and JSON pointer with no code per key.
// The files on disk are never written. Engine-free.
#pragma once

#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "../kernel/registry.hpp"
#include "settings_json.hpp"

namespace npci
{
class SettingsStore
{
  public:
    // The text of a file with the session's changes applied. Returns `original` itself when there are none
    // or it does not parse.
    std::string apply(const std::string& file, const std::string& original) const;
    // A change of 1 value. `original` is the file's text on disk, used to check that the pointer names a place
    // that exists or can be made and that the kind of an existing value is kept. A none value takes the change back.
    bool set(const std::string& file, const std::string& original, std::string_view pointer, const Value& value,
             std::string& error);
    // Takes every change of a file back. True when there were any.
    bool reset(const std::string& file);
    bool changed(const std::string& file) const;

    // The value at a pointer of a JSON text. False when there is none.
    static bool get(const std::string& text, std::string_view pointer, Value& out);
    // Every value of a JSON text as a table pointer to value. Lists and tables are walked to their leaves.
    static Value leaves(const std::string& text);

  private:
    // file, then pointer to the JSON text of the value, in the order the changes were made
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> changes_;
};
} // namespace npci
