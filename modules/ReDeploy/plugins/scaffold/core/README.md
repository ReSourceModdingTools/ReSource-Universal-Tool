# @NAME@

A native plugin for the R5 SDK, made with ReSource Universal Tool.

## Build

`build.ps1` writes `bin/@NAME@.dll`. It finds the installed Visual Studio C++ tools and Windows SDK by itself.
@SDK_NOTE@
The Build button of New plugin in ReDeploy runs the same script.

## Install

Press Add in ReDeploy, then Plugin or .zip file. Removing and undoing are there too. The SDK alone loads 1 plugin. More need
Plugin Loader, which ReDeploy installs.

## Files

`plugin.cpp` loads and unloads the features. `plugin.hpp` is what they can use of the host: log lines, interfaces and
callbacks. `build-profile.json` lists the sources, and any new .cpp file must be added there.

@FEATURES@
