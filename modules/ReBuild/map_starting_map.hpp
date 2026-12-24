#pragma once
// The map ReBuild opens when it starts, remembered in the host's existing ImGui INI.
#include "foundation/core.hpp"
#include "formats/map_document.hpp"
namespace rsr::map
{
struct StartingMap
{
    StartMap kind = StartMap::Empty;
    fs::path file; // the last map of the user's own; kept while another kind is chosen and when it goes missing
};
// Register before first NewFrame, like the recent projects.
void initialize_starting_map();
const StartingMap &starting_map();
// A file is named by an absolute path; any other kind keeps the file remembered so far.
void choose_starting_map(StartMap kind, const fs::path &file = {});
// The first start offers the reference map once. False when it was offered before, or when nothing is remembered
// (no settings file), as every start would then be the first.
bool reference_map_offer_due();
void reference_map_offered();
void test_starting_map();
}
