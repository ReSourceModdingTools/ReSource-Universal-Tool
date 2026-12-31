#pragma once
// The characters of ReDirect scenes. A scene names a character by its class and AI settings, or by a model somebody
// chose. An installed model is never changed; one that is still open, or that this game does not have, is looked up
// among the models the installed AI settings give that character, when the map is built.
#include "formats/map_document.hpp"
#include "formats/map_requirements.hpp"
#include <atomic>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace rsr::map
{
struct SceneModelSources
{
    ModelSourceLookup source; // empty result: nothing can be said about any model
    // Models of a character, best group first (npc_role_models).
    std::function<std::vector<std::vector<std::string>>(std::string_view classname, std::string_view aisettings)> models;
    // Every model with the file name of this one: a port keeps the file name and gets a folder of its own.
    std::function<std::vector<std::string>(const std::string &model)> copies;
    // Labels of every animation a model has, as the game compares them. problem: why they could not be read.
    std::function<std::vector<std::string>(const std::string &model, std::string &problem)> sequences;
};
SceneModelSources installed_scene_models(const std::atomic_bool *cancel = nullptr, std::string map = {});
// The document to build when the text of a scene changes; nothing when every scene can stay as it is.
std::optional<Document> with_scene_models(const Document &, const SceneModelSources &,
                                          std::vector<std::pair<ObjectId, std::string>> &warnings);
void test_scene_models();
}
