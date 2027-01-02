#pragma once
#include <string>

// A part of the program whose results are kept between runs. Its version is a hash of the machine code that the named
// functions can reach, so the kept results become old when that code changes and stay when anything else does.
// app/tools/reader_version.py works it out from the objects of the build; `part-versions` prints it.
#define RUT_VERSIONED_PART(name, ...)                                                                                  \
    extern "C" const void *const rut_part_##name[];                                                                    \
    extern "C" const void *const rut_part_##name[] = {__VA_ARGS__}

// In a source file that decides when, where and on how many cores work runs, and never what comes out of it: a change there
// leaves the kept results of every part as they are.
#define RUT_ASIDE_FROM_PARTS(name)                                                                                     \
    extern "C" const char rut_aside_##name[];                                                                          \
    extern "C" const char rut_aside_##name[] = #name

namespace rsr
{
// 1 JSON object: {part: version}.
std::string part_versions();
}
