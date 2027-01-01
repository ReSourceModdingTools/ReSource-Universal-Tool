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

`features.hpp` lists the features. `plugin_host` loads and unloads them and offers interfaces and callbacks; `plugin_output`
writes to the console. Both are shared by every plugin of ReSource Universal Tool. `build-profile.json` lists the sources,
and any new .cpp file must be added there.

## Lines in the console

Each line is `[@NAME@] event name=value`. Use `plugin::log` and `plugin::warn` for text, `plugin::hook_set` and
`plugin::hook_failed` for a hook or patch, `plugin::event` for something that can happen often (it counts), and
`plugin::value` for a value of the state. With Plugin Loader installed, `plugin_state @NAME@` prints the state and
`plugin_verbose @NAME@` turns on the lines of `plugin::detail`.

@FEATURES@
