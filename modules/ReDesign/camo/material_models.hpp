#pragma once
// The models of the installed game and mods that draw with a material, for the Material tab. They come from the model
// data that the Camo tab reads from the packages. UI thread.
#include "engine/material_preview.hpp"
#include <string>
#include <vector>
namespace rsr
{
struct MaterialModel
{
    std::string name; // asset name
    std::uint64_t guid = 0;
    fs::path package;
    unsigned skin = 0; // the first one with the material
};
struct MaterialModels
{
    std::vector<MaterialModel> models; // by name
    bool reading = false;
    std::string error;
};
// Starts reading the models when nothing did yet. The result stays valid until the next call.
const MaterialModels &models_with_material(std::uint64_t material);
// Fills in what draws the model. False while its packages open, and when they can't be; error then says why.
bool material_model_request(const MaterialModel &model, MaterialPreviewRequest &request, std::string &error);
}
