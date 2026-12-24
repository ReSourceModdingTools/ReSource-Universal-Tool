#pragma once
#include <filesystem>
#include <string>

// The Scripts and Sheets pages of ReBuild's Outliner: what the scripts of the map are connected to
// (formats/map_script_links.hpp), and sortable lists of the names its entities use.
namespace rsr::map_editor_detail
{
struct State;
namespace script_outliner
{
bool shown();
void close();                        // back to the Outliner and Layers
void tabs(State &s, bool outliner);  // outliner: also draws the Outliner tab, for a pane that has none
bool draw(State &s);                 // false when neither page is open
}
namespace entity_scripts_ui
{
// Shows a script in Properties at a place in its text: a script of the project, or a game script to read.
void open_script_at(State &s, int document, const std::filesystem::path &file, const std::string &name,
                    std::size_t offset, std::size_t length);
}
}
