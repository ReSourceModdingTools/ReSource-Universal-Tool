#pragma once
// NPC settings a map ships itself. The S3 server and client both read scripts/aisettings through the engine
// filesystem at level start, and mounted VPKs win over the game's loose files, so a settings file inside the map VPK
// (client and server sets alike) replaces the stock one on that map only. The files are the installed game's own
// with only the requested keys changed; stock files are never touched.
// An NPC asks for a key with the entity key <override_prefix><settings key> (foundation/profiles/rebuild/npc-game-data.json).
#include "foundation/core.hpp"
#include "formats/map_document.hpp"
#include <map>
#include <string>
#include <string_view>
#include <vector>
namespace rsr::map
{
class AiSettingsRequests
{
  public:
    struct Value
    {
        std::string key, value, npc;
    };
    struct Profile
    {
        std::string name;
        std::map<std::string, Value> keys; // by lower-case key
    };
    // Adds the settings keys an NPC entity asks for. Throws when 2 NPCs of 1 profile ask for different values:
    // the game holds 1 settings record per profile.
    void collect(const Entity &entity);
    const std::map<std::string, Profile> &profiles() const { return profiles_; } // by lower-case profile name
  private:
    std::map<std::string, Profile> profiles_;
};
struct AiSettingsFile
{
    std::string route; // scripts/aisettings/<file>
    Bytes bytes;
    std::filesystem::path origin;
    std::string note;
};
// The settings text with each key set in the profile's own block; every other byte stays as it was. Throws when the
// text has no settings block or a key names a nested block.
std::string edit_ai_settings(std::string_view text, const std::vector<std::pair<std::string, std::string>> &values);
// Builds the files from the first of `installs` that has NPC settings. Throws with the reason when it cannot.
std::vector<AiSettingsFile> build_ai_settings(const AiSettingsRequests &requests,
                                              const std::vector<std::filesystem::path> &installs);
void test_map_ai_settings();
}
