#pragma once
#include <span>
#include <string>

namespace rsr::rewire
{
// Command line: script-check. Returns the exit code of the program.
int run_script_check(std::span<const std::string> args);
}
