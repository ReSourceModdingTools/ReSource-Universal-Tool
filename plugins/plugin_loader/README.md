# Plugin Loader

The SDK loads 1 DLL from its plugin folder. `PluginLoader.dll` is that DLL, and it loads every plugin named in its list.

ReDeploy installs and removes it like any plugin. DLLs that are already in the SDK's plugin folder move to the loader's folder and are added to its list in the same change. Rolling the change back undoes both.

```text
bin/x64_retail/
  plugins/
    PluginLoader.dll      the only DLL here
  plugin-packages/
    plugins.txt           the list
    YourPlugin.dll
```

`plugins.txt` holds 1 file name per line. Plugins start from top to bottom and stop in reverse order, so a plugin that another one needs goes above it. A line that starts with `#` is off. Without the file no plugin starts. A plugin that is missing, damaged or refuses to start is reported, and the others still load.

`pluginsystem_listplugins` in the console shows every plugin and its state. When the SDK already has a command of that name, the loader's is `pluginsystem_listmanaged`.

## Ask plugins what they do

| Command | What it does |
|---|---|
| `plugin_state [part of a name]` | Prints the state of the plugins: hooks, counters, last error and their own values |
| `plugin_verbose [part of a name] [0 or 1]` | Turns the detail lines of the plugins off or on |

They reach every loaded DLL that was built with `foundation/plugin_output.cpp`. The form of the lines is in `docs/manual/steps/live-test.md`. The loader also gives those plugins the SDK's own way to print, so each line has the name of its plugin. Through the SDK's plugin interface the name of a plugin that the SDK did not load itself is `UNKNOWN PLUGIN`.

## Build and test

Set `RUT_SDK_ROOT` to the SDK source with its Release libraries built.

```powershell
powershell -File plugins/build_plugin.ps1 -Plugin plugin_loader
powershell -File plugins/build_plugin.ps1 -Plugin plugin_loader -Tests
```

The tests need no SDK. The first loads real DLLs in a process of its own and checks the order, the reverse unload, a missing file, a damaged file, a plugin that is off, one that refuses, a name listed twice and a path that leaves the folder. The second checks the lines, the state and the switch for detail.
