#pragma once
#include "modules/ReBuild/map_prop_scatter.hpp"
namespace rsr::map
{
// Store the current Editor::document_state_id() in preview.source_state_id after generation.
struct MapPropScatterState
{
    PropScatterOptions options;
    PropScatterResult preview;
    std::string status;
    bool options_changed{true};
};
}
