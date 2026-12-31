# ReSource Universal Tool (RUT)

RUT is one tool for ReSource modding in TF|2 and Apex Season 3. It has packers,
unpackers, readers, writers and generators for almost every asset type: models,
animations, textures, materials, shaders, particles, UI, audio, maps, scripts
and weapons.

Its editors and modules cover the whole job. Open game files, export and port
assets, edit them, build packages and mods, and manage installed mods.

## Requirements

- Windows 10 or 11, x64, and a Direct3D 11 (D3D11) graphics driver
- Your own installation of the game

Nothing else has to be installed. The ZIP holds the Python and .NET runtimes RUT
uses, and RUT makes the indexes, schemas and caches it needs from your game files.

Optional, only for the features listed:

- RePak: RPAK packing from the RePort command line. The bundled RePackage covers
  packing in the app.
- Blender: the Blender bridge and transfers. Set its path in the Blender settings.
  The animation add-on is in [blender/](blender/README.md).
- Ghidra and JDK 21+ with `javac` (found through `JAVA_HOME`): native analysis
- `cmd_Decompiler.exe` (separate project, not included), on `PATH`: rebuilding a TF|2
  reflection shader that no ready conversion covers
- RenderDoc (`renderdoccmd.exe`), NVIDIA Nsight Systems (`nsys.exe`) and the
  Windows Graphics Tools optional feature (`dxcap.exe`): native GPU and
  performance captures
- Codec DLLs of your own games: RUT finds the Miles and Oodle decoders in the game
  folder. RADA audio of later games needs its RAD Audio DLL (`radawin64.dll`,
  `radaudio.dll` or `radaudio_decode.dll`).

## Run

1. Extract the entire win64 ZIP into a writable directory. Keep the folders together.
2. Open `RUT/build/resource_universal.exe`. RUT finds the game and Python itself and
   asks for them only when it cannot. On the command line, use
   `resource_universal.exe setup --game <folder> --python <python.exe>`.
3. The first start reads the game files once in the background. The status bar shows
   the progress. Later starts read only new and changed files.
4. Open a package in ReSearch. Select an asset to preview it or use
   **File > Port selected assets** to prepare a conversion.

For command help, run `.\build\resource_universal.exe help` from the RUT directory.

Game files and proprietary codecs must come from your own installations.
Shader recipes may need material exports and validation receipts.

## Conversion and design

RePort holds every conversion in four lanes: Packages, Models (model and animation
conversion), Shaders and Materials. ReShader is the shader designer: stack features
on a shader family, preview them and build a shader package. ReDesign is the
material designer: pick a shader, edit its Uber values and render state, and fill
texture slots from DDS files or game textures.

## Build from source

You only need this to build RUT yourself. To just use it, download the win64 ZIP
from the Releases page.

### Install first

1. Windows 10 or 11, x64.
2. [Visual Studio 2022 or newer](https://visualstudio.microsoft.com/downloads/)
   (Community or Build Tools) with the **Desktop development with C++** workload.
   It provides the MSVC x64 compiler (C++20) and the Windows SDK (`rc.exe` and the
   D3D11 libraries).
3. [.NET 10 SDK](https://dotnet.microsoft.com/download/dotnet/10.0), x64, installed
   in the default location (`%ProgramFiles%\dotnet`), where the build looks for it.
   It builds ReMDL and RePackage. No NuGet downloads are needed.
4. [Python 3.12 or newer](https://www.python.org/downloads/) with Tk, on `PATH`.
   The build runs it to generate `catalog.json`.
5. [Git](https://git-scm.com/download/win) 2.42 or newer, to clone the repository
   (it uses SHA-256 object names) and for `app/tools/package_release.py`, which
   publishes the files listed by `git ls-files`.
6. Windows PowerShell 5.1, included with Windows, runs `build.ps1`.

### Build

In PowerShell:

```powershell
git clone https://github.com/ReSourceModdingTools/ReSource-Universal-Tool.git
cd ReSource-Universal-Tool
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Release
.\build\resource_universal.exe
```

`build.ps1` finds Visual Studio by itself, so a developer shell is not needed. To
pick a specific installation, add `-CompilerEnvironment <path to vcvars64.bat>`.

### Make a release ZIP

```powershell
python app/tools/package_release.py --out release
```

This copies the files git would publish into an empty folder, builds them there
and writes `release\RUT-<version>-win64.zip` with a `MANIFEST.json` of SHA-256
hashes.

### Notes

- The game plugin DLLs under `plugins/` and `foundation/runtime_diagnostics/build/`
  are included prebuilt. Rebuilding them needs an R5 SDK source folder, set in
  `RUT_SDK_ROOT` or `RESOURCE_SDK_ROOT`, depending on the plugin's build script.

## Modules

The default ribbon is optional and can be collapsed.

Every module is on the ribbon at the top of the window. The screenshots show each module with real game content loaded.

### ReSearch

![ReSearch](docs/screenshots/research.png)

![ReSearch](docs/screenshots/research-2.png)

![ReSearch](docs/screenshots/research-3.png)

![ReSearch](docs/screenshots/research-4.png)

![ReSearch](docs/screenshots/research-5.png)

![ReSearch](docs/screenshots/research-6.png)

![ReSearch](docs/screenshots/research-7.png)

![ReSearch](docs/screenshots/research-8.png)

![ReSearch](docs/screenshots/research-9.png)

![ReSearch](docs/screenshots/research-10.png)

Opens TF|2 and Apex Season 3 game files: RPAK (versions 6 to 8), STARPAK, VPK, Miles audio banks and WAV files. You can browse assets by name, GUID or type, follow dependencies, and preview models, animations, textures, materials, particle effects, text and audio. Selected assets export to SMD, CAST, RMAX, QC, OBJ or STL for models and DDS or PNG for textures, with their dependencies if you want them. It can also edit some fields in place (weapon and settings data, data tables, scripts), rebuild patched RPAKs into one, and send assets to RePort, RePackage, ReIgnite or Blender.

### ReBuild

![ReBuild](docs/screenshots/rebuild.png)

![ReBuild](docs/screenshots/rebuild-2.png)

![ReBuild](docs/screenshots/rebuild-3.png)

![ReBuild](docs/screenshots/rebuild-4.png)

![ReBuild](docs/screenshots/rebuild-5.png)

![ReBuild](docs/screenshots/rebuild-6.png)

![ReBuild](docs/screenshots/rebuild-7.png)

Map editor for Apex Season 3. You can build with brushes and terrain, place props, entities, lights, triggers, water and particles, and edit textures per face. It imports TF|2 (BSP 37) and Apex Season 3 (BSP 47) maps. It compiles maps to Season 3 BSP with navigation, AI graph and lighting, and packages the result as a mod. `func_brush` entities are not supported yet.

### Home

![Home](docs/screenshots/home.png)

The start page. It lists every module with a short description and a search box, and has quick actions to browse packages, start a new project, open a map or port assets. It also reopens the current project. The Modules button opens a searchable grid of all modules, where you can pin modules and switch the module bar between the ribbon and pinned tabs.

### RePort

![RePort](docs/screenshots/report.png)

Converts TF|2 and other source assets into Apex Season 3 assets. It has 4 lanes: Packages (inspect, plan and port selected assets into a new folder, with an optional RPAK build), Models (Source MDL to Season 3 RMDL, rigs, animations and physics), Shaders and Materials (TF|2 shaders and VMT materials to Season 3 shaders and MATL). Missing dependencies are listed before a port runs, and original files are never changed.

### RePackage

![RePackage](docs/screenshots/repackage.png)

Builds RPAK packages from loose assets. You add files or folders, it finds companion files (VG, PHY, rigs, animations, material textures and shaders) and checks the list, then builds with RePackage.exe. Output targets are TF|2 RPAK version 7 and Apex Season 3 RPAK version 8 with STARPAK streams.

### ReIgnite

![ReIgnite](docs/screenshots/reignite.png)

Particle effect editor for Apex Season 3 EFCT. It opens effects from RPAKs, from packages loaded in ReSearch or from JSON, and lets you edit, add, copy, reorder and delete elements and operators with undo. A 3D viewport plays the effect while you edit. Results save as JSON, as a new RPAK or into an existing RPAK. A command line pipeline converts TF|2 PCF particle systems into EFCT.

### Project

![Project](docs/screenshots/project.png)

Keeps track of the files in a project and the jobs that made them, shown as a graph, cards or a table. When a source file changes, dependent outputs are marked stale and can be rebuilt. Workflows chain steps across modules (for example texture to Atlas to RePackage) and run them in order.

### ReMDL

![ReMDL](docs/screenshots/remdl.png)

Model compiler and decompiler. It compiles QC files to TF|2 MDL and to Apex Season 3 RMDL with VG, RRIG and RSEQ, and decompiles MDL and RMDL back to QC and SMD. It also builds rigs, animations, collision, ragdolls and BVH data. A built in QC editor and 3D preview show the input and the compiled model.

### ReShader

![ReShader](docs/screenshots/reshader.png)

Shader designer. You stack layers from a feature library, pick a shader family and preview the surface live. It compiles the result to HLSL, checks it against a reference game shader, and exports or packs it. A finished shader can be sent to ReDesign to make materials with it.

### RePaint

![RePaint](docs/screenshots/repaint.png)

Camo and skin tool for Apex Season 3. It builds a camo palette from DDS layers, applies the palette to a Season 3 RMDL as extra skins, and builds a camo material that uses it.

### ReDesign

![ReDesign](docs/screenshots/redesign.png)

Material designer for Apex Season 3. You start from a game material as a reference, fill texture slots with DDS files or game textures, set the render state and preview it on a sphere or cube. It validates the material and can save and pack it into an RPAK. A built in library browses the materials in the loaded game packages.

### Buffers

![Buffers](docs/screenshots/buffers.png)

Editor for a material's Uber buffer (the block of shader constants stored in a material). It reads the fields from the shader, lets you edit or reset each value and exports the edited buffer. It works with ReShader and ReDesign.

### Atlas

![Atlas](docs/screenshots/atlas.png)

Packs images into texture sheets. Inputs are PNG, TGA, BMP, JPG, TIF, DDS and VTF. UI mode makes a UI image atlas (DDS and UIMG recipe) and particle mode makes a flipbook texture array with frame timing for effects. It exports Apex Season 3 assets with a RePackage build list and shows the packed sheet and flipbook playback.

### ReInterface

![ReInterface](docs/screenshots/reinterface.png)

UI widget editor. You draw layers (shapes, text and images), set anchors and arguments, and add animation such as fades, slides and pulses. Visible image layers export as an Apex Season 3 UI atlas recipe with a HUD script that shows and hides them.

### ReInterface: Prompts

![ReConnect](docs/screenshots/reconnect.png)

The Prompts tab of ReInterface, before a module named ReConnect. Interaction editor for Apex Season 3. You create interactable objects with prompts (press, hold or alternate) and actions such as doors, sounds, effects, animations, movement, spawns, ziplines and messages. It shows a live preview, generates the scripts, validates them, saves them as a mod and installs it. Objects can be imported from a map or picked in ReBuild.

### Mod browser

Finds the mods of the community, installs them with everything they need, and keeps them up to date. Every version is there with what changed in it. It also installs mods from an archive on your PC, and packs and publishes your own.

### ReLocalize

![ReLocalize](docs/screenshots/relocalize.png)

Localization editor for TF|2 and Apex Season 3. It loads language files and exported LOCL tables, compares and merges them, and lets you edit strings. Checks find unresolved "#TOKEN" references and characters missing from a chosen font. Output is always written to a new file, and the original formatting is kept.

### Native RUI

![Native RUI](docs/screenshots/native-rui.png)

Works with the game's own UI widgets: TF|2 RUI version 30 and Apex Season 3 RUI version 39. It decompiles widgets from RPAKs into editable projects, lets you change arguments, styles, curves, transforms and images, and recompiles them into RPAKs. Batch actions decompile, recompile and validate whole packages. TF|2 widgets can be converted to Season 3 from the command line.

### ReAudition

![ReAudition](docs/screenshots/reaudition.png)

Audio editor for Miles sound banks. It opens Miles projects, banks and WAV files, plays events, and edits events, clips, buses and effects (EQ, filters, compression, delay, reverb and more). It compiles Apex Season 3 Miles banks and packages them as an installable audio mod.

### ReDirect

![ReDirect](docs/screenshots/redirect.png)

Scripted sequence editor for Apex Season 3. A scene holds characters, props, positions and zones on a timeline of animation clips, shown in a 3D view with the map. Scenes save as JSON and export as a mod that can be installed into the game.

### ReWire

![ReWire](docs/screenshots/rewire.png)

Script editor for VScript (Squirrel) files. It browses a script folder, edits files, and finds and replaces across them. Compile checks the scripts with the game's own SERVER, CLIENT and UI script VMs and lists the errors. The `script-scaffold` worker command starts a new menu or HUD element, in a new mod or an existing one.

### ReEngineer

![ReEngineer](docs/screenshots/reengineer.png)

Analysis of game binaries. It catalogs an install, scans executables and DLLs (functions, strings, imports, RTTI), runs Ghidra for pseudocode and stores the results in a searchable database. It can find callers of a function, attach a debugger, and record CPU and GPU traces.

### ReArmory

![ReArmory](docs/screenshots/rearmory.png)

Weapon editor for TF|2 and Apex Season 3 weapon files. It shows every key with its source, including inherited base files and mods, derived stats such as damage falloff, and checks keys against the game. You can create or duplicate weapons, edit and save them, preview the weapon model, and export a mod that installs through ReDeploy.

### ReDeploy

![ReDeploy](docs/screenshots/redeploy.png)

Manager for mods installed in Apex Season 3. It scans installed mods, shows their files, load order and conflicts (overridden files, duplicate ids, same pak names, missing files), and enables or disables mods. Every change is backed up and listed in a history that can be rolled back.

NPC Intellect is a built-in plugin that ReDeploy installs: Soldiers fight as a squad under a Shield Captain, on any map. They pin you down and flank, ambush, breach doors, clear rooms and call for backup. They have to see or hear you first, tell each other what they know and search for you, and they can panic or surrender. You can distract them, stop their alarms, listen to their radio or execute them from behind. Medics, snipers and other specialists bring their own weapons and gadgets. Their voice lines are copied from your own Titanfall 2 installation when the plugin is installed. Without Titanfall 2 the plugin works and the Soldiers stay silent; install Titanfall 2 later and press Add voices. Scripts can read and change everything it does, see [NPC Intellect in scripts](docs/npc_intellect_scripting.md).

RePaintCompanion is a built-in plugin that ReDeploy installs: it adds the camos of installed mods to the game's camo list. Camos made with RePaint or ported with RePort need it, on the server and on every client. ReDeploy says so when a mod needs a plugin that is missing or switched off.

ReSource Graphics Debug and ReSource CPU Debug are built-in plugins that measure a running game. ReDeploy builds, installs and sets them up, and ReEngineer turns their captures into a report.

### Settings

![Settings](docs/screenshots/settings.png)

Settings in one searchable page: tool paths, interface and theme, key bindings with presets, decoders (Oodle, Miles), default export formats for textures and models, 3D preview options, Blender and file associations.

## License

RUT is Copyright (c) 2026 ReSource Universal Tool contributors, licensed under the [GNU General Public License v3.0 or later](LICENSE.txt). See the
[third-party notices](THIRD_PARTY_NOTICES.md) for bundled components.

## Credits

Titanfall, TF|2 and Apex Legends, their names, trademarks, game content and
assets, including the game content shown in the screenshots above, are the
property of Respawn Entertainment and Electronic Arts. RUT is an unofficial
community tool and is not affiliated with or endorsed by Respawn Entertainment
or Electronic Arts. The GPL license covers RUT's own code only, not their
material.
