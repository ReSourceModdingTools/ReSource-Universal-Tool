// A DLL made of several plugins. Each of them is a part: its folder in plugins/ stays what it is, and
// plugins/build_plugin.ps1 links the parts that the pack's plugin.json lists, in that order, with this host. What the
// host knows about them is the table below, which the build writes. Nothing here knows a name.
//
// The host starts the parts in order, each on its own: a part that refuses, throws or breaks is reported and left out,
// and the others run. plugin_parts.txt beside the DLL says which parts are off or on: "off NAME" or "on NAME" per line,
// # starts a comment. NAME is the file name of the DLL the part is on its own, with or without .dll.
#pragma once

#include <cstddef>

namespace resource
{
struct PackPart
{
    const wchar_t *file;    // the DLL it is on its own
    bool on;                // without a line in plugin_parts.txt
    const char *unless;     // stays out when a part before it has set the hook with this name, which does the same job
    bool (*load)(const char *self, const char *sdk);
    bool (*unload)();
};

// From the build.
extern const char *const kPackName;
extern const PackPart kPackParts[];
extern const std::size_t kPackPartCount;
} // namespace resource

// True when this DLL has the plugin of that file name inside and runs it. PluginLoader asks it before it loads a DLL,
// so that an old line in plugins.txt does not start a part twice.
extern "C" __declspec(dllexport) bool ResourcePackRuns(const wchar_t *file);
