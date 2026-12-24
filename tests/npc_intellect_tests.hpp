// Shared by the test files of plugins/npc_intellect. Each subject has its own file npc_intellect_<subject>_tests.cpp
// that registers its tests with a Suite object; npc_intellect_tests.cpp holds main and runs them all by name.
#pragma once

#include <filesystem>

namespace npci_tests
{
// Prints PASS or FAIL and the name, and counts the failure.
void check(bool good, const char* name);
// The plugin's profile folder: the shipped data files, read by tests that prove the shipped data loads.
const std::filesystem::path& profile_folder();

struct Suite
{
    Suite(const char* name, void (*run)());
};
} // namespace npci_tests
