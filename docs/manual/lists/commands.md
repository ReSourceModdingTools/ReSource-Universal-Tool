# Commands

Every command of RUT with its actions and options. For how to call them, see [Command line](../command-line.md).

This page is written by `app/tools/manual_lists.py` from the code that reads the commands.

- A value in [ ] can be left out. A value in capitals is a file, a folder, a name or a number.
- "What it does" is the text of the tool itself. It is empty where the tool has none.
- "In the window" says where the same job is in RUT. "No" means that only the command line has it.
- `GROUP ACTION --help` explains every option.

## Groups

| Group | What it is for | Called with |
|---|---|---|
| [ai-data](#ai-data) | NPC settings, behavior selectors and schedules. | the program |
| [audio](#audio) | ReAudition command-line authoring for Season 3 Apex Legends (R5) Miles banks. | the program |
| [bundled](#bundled) | Mods that come with RUT | the script |
| [camos](#camos) | Camos | the program |
| [cleanup](#cleanup) | Owned-output retention and bounded disposable caches for RUT workers. | the program |
| [conversion-batch](#conversion-batch) | Bounded conversion batches. | the program |
| [dialogue](#dialogue) | dialogue tables, conversations and battle chatter triggers. | the program |
| [jobs](#jobs) | Status of running and recent jobs | the script |
| [map-collision](#map-collision) | Map Collision Check | the program |
| [map-soak](#map-soak) | Map Soak Test | the program |
| [maps](#maps) | Map Pipeline | the program |
| [material-buffer](#material-buffer) | Uber Buffer Editor | the program |
| [materials](#materials) | Material conversion | the program |
| [menu-lighting](#menu-lighting) | Menu Scene Lighting | the program |
| [model-collision](#model-collision) | Model Collision Check | the program |
| [models](#models) | Model conversion | the program |
| [mods](#mods) | Mods from Thunderstore and from compressed archives: browse, download, install, update, remove, check, build and publish. | the program |
| [native-analysis](#native-analysis) | ReSource Native Analysis: reproducible, read-only PE64 investigation batches. | the program |
| [native-audit](#native-audit) | Read-only, hash-bound batch native disassembly and feature-gap audit. | the program |
| [packing](#packing) | Asset Packing | the program |
| [particles](#particles) | Particle Pipeline | the program |
| [pipeline](#pipeline) | Typed cross-module batch workflows using the existing shared asset graph. | the program |
| [plugin-scaffold](#plugin-scaffold) | Native plugin projects | the script |
| [plugins](#plugins) | RePlug: native plugins of a game | the program |
| [porting](#porting) | Asset Porting | the program |
| [project](#project) | Typed, persisted asset lineage shared by the ReSource Universal Tool modules. | the program |
| [prop-data](#prop-data) | Health, damage, explosion and break settings of a prop: the prop_data and interaction sections of $keyvalues. | the program |
| [rearmory](#rearmory) | ReArmory weapon editor backend. | the program |
| [reconnect](#reconnect) | ReConnect prompt authoring (S3 / R5Valkyrie) | the program |
| [redeploy](#redeploy) | Installed mod manager (ReDeploy) | the program |
| [relocalize](#relocalize) | ReLocalize: localization for Titanfall 2 and Apex Legends (R5) - Season 3 | the program |
| [resync](#resync) | ReSync: network variables, remote functions and client commands for game scripts. | the program |
| [rui](#rui) | RUI Native Tools | the program |
| [rui-project](#rui-project) |  | the program |
| [runtime-diagnostics](#runtime-diagnostics) | RSGD / RSCPUD & Engine Capacity | the program |
| [script-scaffold](#script-scaffold) | New menus and HUD elements | the script |
| [sequence](#sequence) |  | the program |
| [shader-design](#shader-design) | Shader design | the program |
| [shaders](#shaders) | Shader conversion | the program |
| [source-bloom](#source-bloom) | Source Bloom Shader | the program |
| [source-customization](#source-customization) | Source Camo & Materials | the program |
| [source-exposure](#source-exposure) | Source Exposure Shaders | the program |
| [studio](#studio) | ReMDL | the program |
| [tf2port](#tf2port) | Port the Titanfall 2 assets a mod needs from the Titanfall 2 install on this PC | the program |

Not listed here, because they have no list of options: `atlas`, `efct-edit`, `research`, `shader-native`.

Old names that still work: `interact` is `reconnect`, `retriever` is `research`.

## Built-in commands

The text of `resource_universal.exe help`:

```text
  capabilities [--report FILE]
  list|inspect|validate PACKAGE... [--match PATTERN] [--type TYPE] [--guid HEX]
  list|plan|validate|export PACKAGE... [--primary-package INPUT_PATH]  (select roots from that input, retain every dependency provider)
  plan|export PACKAGE... --all|--match PATTERN|--guid HEX [--with-dependencies|--rig-animations] [--dependency-root FOLDER] [--no-auto-dependencies] [--raw] [--dds]
  export ... --out NEW_DIRECTORY [--threads N] [--model-format native|smd|cast|rmax|qc|qci|obj|stl] [--model-lod N] [--model-skin N] [--report FILE]
  list ... [--format json|csv|guids] [--list FILE]
  validate ... [--payloads] [--threads N]
  texture FILE.vtf --out NEW_FILE.dds
  self-test
  maps capabilities|inspect|recover|resolve [OPTIONS]
  map-editor [MAP.rmap|MAP.map|MAP.bsp]
  map-import-bsp INPUT.bsp NEW_OUTPUT.rmap
  map-bsp-inventory INPUT.bsp
  map-recover-bsp INPUT.bsp NEW_DIRECTORY [--partition-root DIR]
  map-material-source-report INPUT.bsp PACKAGE... [--gpu]
  map-navmesh-from-bsp BSP MAP_NAME NEW_DIRECTORY
  map-ai-graph-bake BSP LARGE.nm MAP_NAME OUT_DIR
  map-compile-plan MAP [--threads N]
  map-compile-candidate MAP NEW_DIRECTORY mp_NAME [--threads N] [--memory-mib N] [--gpu-preview] [--particle-provider RPAK]...
  map-compile-candidate ... [--bake-lighting --luxel-size N --ambient N] [--isolate-assets --asset-provider RPAK] [--navmesh --nav-hulls MASK --nav-memory-mib N --nav-gpu] [--ai-graph]
  map-compile-candidate ... --s3-mod MOD_PARENT MOD_FOLDER VERSION MATCH.gnut [--residency-contract JSON] [--cube-provider SAMPLES.bin CUBEMAPS.vtf] [--mod-asset RPAK_OR_STARPAK]...
  map-ai-graph-validate FILE.ain
  map-navmesh-generate MAP NEW_DIR mp_NAME [--hulls MASK] [--threads N]
  map-navmesh-validate FILE.nm
  map-navmesh-query FILE.nm SX SY SZ EX EY EZ
  map-isolate-assets MAP --map-name mp_NAME --provider RPAK... --out NEW_DIR
  map-validate-candidate FILE.bsp
  map-particle-precache MAP --map-name mp_NAME [--provider RPAK]... [--out NEW_DIRECTORY]
  map-package-mod --candidate DIR --parent DIR --folder NAME --map mp_NAME --version V [--asset RPAK_OR_STARPAK]... [--particle-contract JSON] [--files vpk|rpak] [--game-folder DIR]
  map-mod-to-rpak --mod DIR | --mods DIR [--dry-run] (moves the files in the VPKs of installed map mods into RPAKs; needs the RPAK-Only Maps plugin)
  patch PACKAGE [--guid HEX] [--set INDEX=VALUE | --set-file INDEX=FILE] [--out DIRECTORY | --overwrite]
  patch PACKAGE [--put PACKAGE[|GUID[=GUID],...]]... [--take GUID]... [--next-patch] --out DIRECTORY | --overwrite (assets of any type)
  flatten PACKAGE --out NEW_DIRECTORY
  dedupe-streams PACKAGE...
  wrap-pak FOLDER --out NEW_FILE.rpak
  animation-roots PACKAGE... --guid RIG (animations that lost the rotation of the root bone)
  setup [--game FOLDER] [--python FILE] (only when RUT did not find them itself)
  index [FOLDER_OR_PACKAGE...] [--cache FILE] [--threads N] (the game folder is indexed by itself)
  packages FOLDER... (the RPAKs in these folders that the game opens, without the files of older patches)
  material-references [--report FILE] (1 game material for each shader type and shader set)
  locate [--cache FILE] --guid HEX|--name-exact NAME
  efct-probe COMMON EFFECTS --out NEW_JSONL [--effect-package N] [--resolution N]
  efct-templates
  efct-new --template ID --name NAME --out FILE.rpak|FILE.json [--force]
  efct-pack IN.json OUT.rpak [--force]
  efct-unpack IN.rpak [--asset NAME|GUID] OUT.json [--force]
  export ... [--texture-format dds|png|metadata] [--mip all|N] [--layer N] [--face N] [--slice N] [--texture-alpha preserve|opaque|invert]
  efct-report PACKAGE... [--threads N] [--seed N] [--sample-time SECONDS] [--report FILE]
  water-materials PACKAGE...
  water-library PACKAGE...
  map-tf2-s3-lighting SOURCE.bsp OUTPUT.lighting.bsp
  map-harvest-presets MAP... [--game DIR] [--out DIR] [--coverage F]
  map-material-plan BSP
  map-material-probe BSP PACKAGE...
  map-face-surface IN.rmap OUT.rmap BRUSH FACE [options]
  map-rebuilder-collision-scene PROJECT MODEL_ROOT
Module groups: [--project FILE] GROUP [ARGUMENTS] (GROUP --help for usage)
  project pipeline maps audio research porting models studio shaders materials material-buffer shader-native
  shader-design atlas particles packing rui rui-project conversion-batch catalog native-analysis 
  menu-lighting runtime-diagnostics source-bloom source-customization camos
  redeploy plugins mods relocalize rearmory cleanup sequence interact efct-edit source-exposure
Exit codes: 0 success, 2 rejected input/unsupported route/failure. Raw export is forensic data, not conversion-ready.
```

## ai-data

| Action | What it does | Values |
|---|---|---|
| `ai-data` | NPC settings, behavior selectors and schedules. | `ACTION: schema, list, settings, new-type, selector, schedule, choices, live-send` [`--root`] [`--name`] [`--source`] [`--selector`] [`--position`] [`--original`] [`--ops`] [`--output`] [`--target mod, map`] [`--kind`] |

## audio

| Action | What it does | Values |
|---|---|---|
| `audio map-events` | Export a v13 event inventory as an S3 audio mod | `BANK` `REFERENCES` `--ship` `--name` `--out` |
| `audio source-export` | Export original retail Miles v13 Bink sources | `BANK` `--out` [`--find`] [`--names`] |
| `audio voice-lines` | Bring recorded voice lines into Season 3 with a line catalog, beside the untouched stock files | [`--rules`] [`--transcripts`] [`--write-index`] [`--bank`] [`--language`] [`--game`] [`--name`] [`--catalog`] [`--out`] [`--no-install`] [`--uninstall`] |
| `audio init` | Create an editable JSON project from a WAV | `PROJECT` `--wave` [`--bank`] [`--event`] [`--codevalue-route-gain-db`] |
| `audio export` | Build a project and its bank files | `PROJECT` [`--ship`] [`--stock-project`] `--out` |
| `audio package` | Export an installable S3 DEVSDK audio mod | `PROJECT` [`--ship`] [`--stock-project`] `--out` |
| `audio validate` | Compile a project into a temporary directory | `PROJECT` [`--ship`] [`--stock-project`] |
| `audio wav` | Export a single WAV as an event | `WAVE` [`--ship`] `--out` [`--bank`] [`--event`] |
| `audio variants` | Build every enemy and environment variant of 1 event | `ACTION: suffixes, list, build, resolve` [`PROJECT`] [`EVENT`] [`--root`] [`--environment`] [`--suffix`] [`--no-enemy`] [`--only-enemy`] [`--mode copy, link`] [`--changes`] [`--replace`] [`--out`] |
| `audio inputs` | List built-in game RTPC inputs, script signals, and curve targets |  |
| `audio stock-list` | List authored events in an existing Miles project and bank | `PROJECT` `BANK` [`--language`] [`--find`] |
| `audio stock-play` | Play an authored event through a local Miles preview session | `PROJECT` `BANK` [`--language`] `EVENT` [`--sdk`] [`--seconds`] [`--silent`] |
| `audio stock-import` | Copy a stock event into an editable JSON project | `PROJECT` `BANK` [`--language`] `EVENT` `OUTPUT-PROJECT` [`--assets`] |

## bundled

| Action | What it does | Values |
|---|---|---|
| `bundled list` | What can be installed | [`--game`] [`--source`] |
| `bundled install` | Install mods and what they need | [`--game`] [`--source`] `IDS` [`--other-mods update, keep`] [`--update`] [`--made`] [`--assets-only`] [`--addition`] |
| `bundled remove` | Remove a mod | [`--game`] `ID` |
| `bundled make` | Make 1 mod into a folder and leave the game as it is | [`--game`] [`--source`] `ID` `--into` |
| `bundled needs` | What each mod needs, from its files, and whether its scripts work with nothing else |  |
| `bundled check` | Compare made mods with their lists of files, and the game with them | [`--game`] `--made` [`--list`] |

## camos

| Action | What it does | Values | In the window |
|---|---|---|---|
| `camos mod` | Make a mod from a camo design | `--source` `--output` [`--game`] [`--package`] | ReDesign: Camos |

## cleanup

| Action | What it does | Values |
|---|---|---|
| `cleanup status` |  |  |
| `cleanup prune` |  |  |
| `cleanup pin` |  | `--path` |
| `cleanup unpin` |  | `--path` |
| `cleanup configure` |  | [`--keep-builds`] [`--keep-failed`] [`--failed-hours`] [`--cache-gib`] [`--min-free-gib`] [`--enabled true, false`] |

## conversion-batch

| Action | What it does | Values |
|---|---|---|
| `conversion-batch` | Bounded conversion batches. | `--manifest` [`--workers`] [`--timeout`] |

## dialogue

| Action | What it does | Values |
|---|---|---|
| `dialogue` | dialogue tables, conversations and battle chatter triggers. | `ACTION: schema, catalog, new, stock, table-new, table, check, export` [`FILE`] [`--game`] [`--mod`] [`--kind dialogue, comms`] [`--edits`] [`--bank`] [`--stock-table`] [`--find`] [`--out`] |

## jobs

| Action | What it does | Values |
|---|---|---|
| `jobs` | Status of running and recent jobs | [`ID`] [`--last`] [`--log`] [`--json`] [`--report`] [`--top`] |

## map-collision

| Action | What it does | Values |
|---|---|---|
| `map-collision` | Check the collision of a map | `ACTION: files, game` `BSP` `--game` [`--packages`] [`--holder`] [`--step`] [`--per-prop`] [`--out`] |

## map-soak

| Action | What it does | Values |
|---|---|---|
| `map-soak plan` | Write the route, items and scripts only | `--mod` [`--map`] [`--game`] [`--out`] [`--profile`] [`--set`] |
| `map-soak` | Play the plan in the game | `--mod` [`--map`] [`--game`] [`--out`] [`--profile`] [`--set`] [`--apart`] [`--executable`] [`--crash-explainer`] |
| `map-soak cleanup` | Remove what an interrupted run left installed |  |

## maps

| Action | What it does | Values | In the window |
|---|---|---|---|
| `maps tf2-s3-delivery` | Restore Titanfall 2 sound entities and publish an offline S3 mod | `--profile` `--out` [`--banks`] [`--audio-only`] [`--install-dir`] | RePort: Output, Titanfall 2 to S3 map delivery |
| `maps convert-materials` | Convert Titanfall 2 BSP world materials with ReShader and RePackage | `INPUT` `--root` [`--work-cache`] [`--profile`] `--map-name` [`--provider`] `--out` [`--prepare-only`] | No |
| `maps convert-tf2` | Convert Titanfall 2 BSP37 to an offline S3 map package | `--source` [`--lump-folder`] [`--recipe`] [`--resource-cpu`] [`--verbose`] [`--resume`] [`--from-stage native-class-facts, recover, troot, convert-materials, bind-materials, model-export, porting, plan-models, isolate-package, private-model-export, bind-models, serialize-props, preserve-render, bind-render, bind-source-lighting, assemble-render, assemble-render-native32, inspect-entities, convert-tf2-s3-entities, bootstrap-player-spawns, prepare-particles, assemble-scene, collision-ir, collision-brushes, prepare-collision-base, bsp-collision, apply-collision, environment-inventory, environment-assets, color-correction-assets, convert-environment, cubemap-assets, assemble-cubemaps, prepare-audio, assemble-audio, assemble-particles, assemble-color-correction, assemble-entities, prepare-source-test, package-source-test, tf2-s3-delivery`] [`--stage`] [`--inspect`] [`--out`] [`--allow-partial`] | No |
| `maps installed-maps` | List the multiplayer maps of the installed Titanfall 2 | [`--source-game`] | RePort: Add, An installed Titanfall 2 map |
| `maps convert-installed` | Extract and convert an installed Titanfall 2 multiplayer map to an offline S3 package | `--source-game` `--target-install` `--map` `--out` [`--resource-cpu`] [`--verbose`] [`--match-script`] [`--prepare-only`] [`--resume`] | RePort: Add, An installed Titanfall 2 map |
| `maps repair-audio-names` | Report or fix audio-name spellings in installed S3 map mods | `MODS` [`--install-dir`] [`--banks`] [`--apply`] [`--backup`] [`--out`] | No |
| `maps capabilities` | Show connected modules and current stage boundaries |  | No |
| `maps install-published` | Install an existing published map package without resolving or replaying producers | `--package` `--install-dir` [`--out`] | ReBuild: Live test in the compile panel |
| `maps prepare-editor-preview` | Bind an editable map to converted materials and models without copying assets | `--document` `--profile` `--package` | No |
| `maps deliver` | Resume configured map producers, publish the mod and clean its owned candidate automatically | [`--profile`] [`--document`] [`--job`] [`--workflow`] [`--terminal-stage`] [`--out`] [`--version`] [`--folder`] [`--resume`] [`--no-resume`] [`--cache auto, off, refresh`] [`--workers`] [`--cpu-threads`] [`--memory-mib`] [`--gpu-workers`] [`--vram-mib`] [`--timeout`] [`--keep-candidate`] [`--no-editor-preview`] [`--install-dir`] | No |
| `maps delivery-profile` | Link successful project map stages into a fresh reusable delivery profile | [`--base-profile`] [`--isolation-revision`] [`--terminal-stage`] [`--from-job`] [`--registry`] [`--version`] [`--source-sha256`] `--out` | No |
| `maps color-correction-assets` | Recover genuine authored RAW LUTs using native source providers | `--bootstrap` `--inventory` `--out` [`--source-profile`] [`--target-profile`] | No |
| `maps convert-color-correction` | Convert an authored LUT through explicit measured source/target domains | `--input` `--source-profile` `--target-profile` `--out` [`--cache-dir`] | No |
| `maps prepare-color-correction` | Preserve authored source grading controls and bind genuine LUT assets | `--bootstrap` `--assets` `--out` | No |
| `maps assemble-color-correction` | Append source grading controls without rebuilding world geometry | `INPUT` `--color-correction` `--out` [`--input-stage`] | No |
| `maps prepare-audio` | Restore source client audio entities and compile original convex soundscape volumes | `--bootstrap` `--out` [`--position-tolerance`] | No |
| `maps assemble-particles` | Refresh source-linked particle sidecars without rebuilding the native world | `INPUT` `--bootstrap` `--particle-contract` `--out` | No |
| `maps assemble-audio` | Append source audio entities/convex contexts without rebuilding world geometry | `INPUT` `--audio` `--out` | No |
| `maps cubemap-assets` | Resolve and export native map runtime cubemap arrays | `REQUEST` | No |
| `maps environment-assets` | Pack and privately bind environment texture dependencies | `REQUEST` | No |
| `maps assemble-cubemaps` | Attach genuine source cube-array sample metadata to target BSP | `INPUT` `--cubemap-assets` `--out` | No |
| `maps convert-environment` | Route Titanfall 2 environment, sky and grading on a collision-ready S3 world | `INPUT` `--spawn-sidecar` `--bootstrap` `--source-bsp` `--attributes` `--serialization` `--model-bindings` `--out` [`--environment-assets`] [`--water-bindings`] [`--defer-color-correction`] [`--color-correction-assets`] [`--halfspace-error-budget`] | No |
| `maps assemble-sky` | Restore source visibility-cell ownership and projected-sky cameras | [`--water-bindings`] `INPUT` `--spawn-sidecar` `--bootstrap` `--source-bsp` `--attributes` `--serialization` `--model-bindings` `--out` | No |
| `maps convert-tf2-s3-entities` | Convert recovered Titanfall 2 entities to S3 partitions | `--entity-inventory` `--model-bindings` `--native-class-facts` `--map` `--out` [`--minimal-bootstrap`] [`--entity-schema`] [`--audio-bank`] [`--particle-bundle`] [`--effect-package`] [`--gameplay-assets`] [`--campaign-script`] [`--base-models`] [`--rules`] | No |
| `maps bootstrap-player-spawns` | Restore original registered human/team spawnpoints using the installed SDK gameplay flow | `--bootstrap` `--map` `--out` [`--playlist`] [`--game-root`] | No |
| `maps bind-source-lighting` | Measure source atlas, directional lighting and vertex/page ownership without claiming target equivalence | `INPUT` `--attributes` `--source-bsp` `--out` | No |
| `maps prepare-source-test` | Prepare a generic receipt-bound source-conversion test candidate | `--profile` `--out` | No |
| `maps package-source-test` | Publish an explicit source-analysis test mod with native stream relocation | [`--keep-candidate`] `--candidate` `--profile` `--parent` `--folder` `--map` `--version` | No |
| `maps assemble-scene` | Attach native private props and preserved source spawn to target render analysis | `INPUT` `--static-props` `--serialization` `--model-bindings` `--bootstrap-entities` `--render-receipt` `--material-bindings` `--out` [`--source-bsp`] [`--source-prop-lighting`] | No |
| `maps assemble-environment` | Restore source environment regions after world collision assembly | `INPUT` `--spawn-sidecar` `--bootstrap` `--source-bsp` `--out` [`--halfspace-error-budget`] [`--environment-assets`] | No |
| `maps assemble-render-native32` | Match source-linked world geometry to verified converted WLDC/native32 shaders | `INPUT` `--attributes` `--material-bindings` `--unlit-base` `--out` [`--source-bsp`] [`--source-sky-only-analysis`] [`--source-rtl-analysis`] | No |
| `maps assemble-render` | Emit source-linked target analysis geometry with converted private material providers | `INPUT` `--attributes` `--material-bindings` `--out` [`--source-bsp`] | No |
| `maps bind-render` | Bind source native render records to recovered object and triangle identities | `INPUT` `--attributes` `--out` | No |
| `maps prepare-collision-base` | Prepare hash-bound analysis base with explicit physical materials and native props | `INPUT` `--material-names` [`--static-props`] `--out` | No |
| `maps preserve-render` | Retain exact source native render records and known lightmap attributes | `INPUT` `--out` | No |
| `maps bootstrap-entities` | Prepare explicit original world/player-start load-test subset, retaining every deferred source entity | `--entity-bindings` [`--include-environment`] `--out` | No |
| `maps native-class-facts` | Recover entity factory registrations from a static target PE | `--input` [`--native-analysis`] `--out` | No |
| `maps bind-entities` | Join preserved source entity KVs with native class and model evidence | `--entity-inventory` `--model-bindings` `--native-class-facts` [`--entity-schema`] `--out` | No |
| `maps inspect-entities` | Inspect recovered source entity KVs with the native map codec | `INPUT` `--out` | No |
| `maps serialize-props` | Serialize source-linked native static props using verified converted model bindings | `INPUT` `--model-bindings` [`--preserve-source-render-classes`] `--out` | No |
| `maps isolate-package` | Privately namespace all converted package assets using the existing typed writer | `INPUT` `--map-name` [`--source-package`] `--out` | No |
| `maps apply-collision` | Apply an independently validated analysis-only world packet | `INPUT` `--packet` `--source-sha256` `--out` `--analysis-only` | No |
| `maps inspect` |  | `INPUT` `--out` [`--source-package`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |
| `maps recover` |  | `INPUT` `--out` [`--source-package`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |
| `maps resolve` |  | `INPUT` `--out` [`--source-package`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |
| `maps bind-materials` |  | `INPUT` `--out` [`--source-package`] [`--tf2-surfaces`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |
| `maps plan-models` |  | `INPUT` `--out` [`--source-package`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |
| `maps bind-models` |  | `INPUT` `--out` [`--source-package`] [`--converted-manifest`] [`--model-resolution`] [`--recovery-receipt`] [`--native-export-receipt`] [`--conversion-receipt`] [`--isolation-receipt`] [`--partition-root`] [`--gpu-preview`] [`--collision-ir`] | No |

## material-buffer

| Action | What it does | Values | In the window |
|---|---|---|---|
| `material-buffer` | Shared automation boundary for the original ReSource tools. | `SHADER` [`--buffer`] [`--values`] [`--output`] | ReShader: Parameters |

## materials

| Action | What it does | Values | In the window |
|---|---|---|---|
| `materials batch` | Convert explicit primary materials; retain successful projects for resuming | `--request` `--output` [`--workers`] | RePort: Materials |
| `materials create` | Author a material from a shaderset, Uber buffer, and render state | `--output` `--package` `--material` [`--pack`] [`--repak`] `--type rgdu, rgdp, rgdc, sknu, sknp, sknc, wldu, wldc, ptcu, ptcs` `--shaderset` `--uber` `--state` [`--texture`] | ReDesign: The material designer |
| `materials convert` | Convert a Titanfall 2 material JSON or VMT with its original textures | `--output` `--package` `--material` [`--pack`] [`--repak`] `SOURCE` [`--normal-tangent-profile packed, float32`] [`--target rgdc, sknp, sknu, sknc`] [`--material-policy strict, compatible`] [`--fog height, vector`] [`--clip`] [`--albedo`] | RePort: Materials |

## menu-lighting

| Action | What it does | Values | In the window |
|---|---|---|---|
| `menu-lighting` | Build authored frontend lighting through the Universal Tool's native codecs. | `--source-maps` `--target-maps` [`--target-script`] [`--target-cubemap`] `--out` [`--tool-root`] [`--keep-intermediates`] | RePort: Add, The light of a Titanfall 2 menu map |

## model-collision

| Action | What it does | Values |
|---|---|---|
| `model-collision` | Check the collision of the models in packages (RPAK). | [`--package`] [`--folder`] [`--source`] [`--source-surfaces`] [`--repair`] [`--game-root`] [`--all`] |

## models

| Action | What it does | Values | In the window |
|---|---|---|---|
| `models` | Original ReSource model bundle converter (development) | `SOURCE` [`--output`] [`--asset-name`] [`--normal-tangent-profile packed, float32`] [`--omit-physics`] [`--input-season 3, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28`] [`--bones`] [`--external`] [`--material-map`] [`--rig-only`] [`--inspect-geometry`] [`--inspect-convex-precision`] [`--plan`] [`--additional-source`] [`--library-map`] [`--adapt-slide`] [`--validate`] [`--verify-sources`] [`--project`] [`--output-map`] [`--source-profile source, apex8, apex10, apex12.1`] [`--modern-model-batch`] [`--model-vg`] [`--modern-rig-season 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28`] [`--native-rig-profile apex-s3-arig4`] [`--native-rig-rson`] [`--native-asset-manifest`] [`--native-sequence-root`] [`--native-sequence-map`] [`--inspect-rig-contract`] [`--rig-contract-asset-version 4, 5, 6, 7`] [`--inspect-model-contract`] [`--external-model-contract`] [`--rig-sequence-order`] [`--external-rig-contract`] [`--rig-sequence-root`] [`--rig-sequence-map`] [`--allow-unresolved-rig-sequences`] [`--rig-position-error`] [`--rig-angle-error`] [`--animation-data`] [`--cache-dir`] [`--rest-rig`] [`--datapoint-basis preserve, legacy-root-z-minus90`] [`--compression-error`] [`--event-policy preserve, omit-prop-script-window`] [`--window-settings`] [`--datapoint-mode reject, sampled`] [`--native-physics`] [`--collision-map`] [`--collision-maps`] [`--surface-manifest`] [`--surface-cache`] [`--source-surface-manifest`] [`--source-surface-cache`] [`--cache-surfaces apex-s3, titanfall2`] [`--refresh-cache`] [`--inspect-surface-cache`] [`--resolve-tf2-surface-ids`] [`--collision-tolerance`] [`--inspect-physics apex-s3-phy20-id1, valve-phy16-id0-vphy256`] [`--convert-physics`] [`--physics-units metres, inches`] [`--physics-basis`] [`--convert-geometry apex-v12.1-vg2`] [`--bone-remap`] [`--mesh-metadata`] [`--metadata-source`] [`--metadata-profile zeroed-shared-vg-mesh48, s3-texture-streaming-mesh48`] [`--geometry-weight-profile packed-three, packed-extended`] [`--workers`] [`--executor process, thread, serial`] [`--target-season 3, 21`] [`--section-mode preserve, sampled`] [`--datapoint-profile converter, template`] [`--datapoint-tail reject, logical, padded`] [`--datapoint-movement dense, sparse-hold`] [`--inspect`] [`--preserve-compatible-physics`] [`--hierarchy-mode reject, valve2013-full-weight-sampled, valve2013-ramp-sampled`] [`--hierarchy-position-error`] [`--hierarchy-angle-error`] | RePort: Models |

## mods

| Action | What it does | Values |
|---|---|---|
| `mods list` | show the mods of the online catalog; changes nothing | [`--game`] [`--search`] [`--category`] [`--section`] [`--sort updated, new, downloads, likes, name`] [`--adult`] [`--deprecated`] |
| `mods categories` | show the categories and sections of the catalog |  |
| `mods pictures` | fetch pictures of mods into RUT's own cache | `WANTED` |
| `mods readme` | show the description of a package | `PACKAGE` |
| `mods changelog` | show what changed in a package | `PACKAGE` |
| `mods versions` | show the versions of a package | `PACKAGE` |
| `mods install` | WRITES into the game: download packages and install them | [`--game`] `WANTED` [`--plugins`] [`--ask-plugins`] [`--game-files`] [`--other-mods update, keep`] [`--take-over`] |
| `mods installed` | show the installed mods and which have an update; changes nothing in the game | [`--game`] [`--offline`] |
| `mods update` | WRITES into the game: install the newest version of installed mods | [`--game`] [`WANTED`] [`--plugins`] [`--ask-plugins`] [`--game-files`] [`--other-mods update, keep`] [`--take-over`] |
| `mods remove` | WRITES into the game: remove installed mods | [`--game`] `WANTED` [`--force`] |
| `mods check` | check a package file before it is uploaded | `ARCHIVE` [`--team`] |
| `mods build` | make a package file from mods | `--output` [`--replace`] `MODS` [`--icon`] [`--readme`] [`--name`] [`--version`] [`--description`] [`--changelog`] [`--changes`] [`--website`] [`--needs`] |
| `mods publish` | UPLOADS a package to the online catalog; --dry-run only checks it | `MODS` [`--icon`] [`--readme`] [`--name`] [`--version`] [`--description`] [`--changelog`] [`--changes`] [`--website`] [`--needs`] `--team` [`--category`] [`--adult`] [`--dry-run`] |
| `mods token` | save, show the state of, or forget the upload token | `WHAT: save, state, forget` |
| `mods about` | show what a mod folder says about itself | `MOD` |
| `mods release` | delete the downloads that an unfinished install left in RUT's own folder |  |

## native-analysis

| Action | What it does | Values |
|---|---|---|
| `native-analysis catalog` | List the .exe and .dll files of a folder and what they depend on, without running them | `--input` `--out` [`--workers`] [`--analysis-root`] |
| `native-analysis perf-report` | CPU use by program and module from a recorded trace (needs xperf) | `--input` `--out` [`--capture-receipt`] [`--stack-min-hits`] [`--local-symbol-dir`] |
| `native-analysis perf-capture` | Record CPU and GPU use with the Windows recorder | `--process` `--out` [`--seconds`] [`--allow-recording`] [`--max-volume-mib`] [`--min-free-gib`] |
| `native-analysis runtime-trace` | Run or attach to a program and record its debugger events, with optional hardware breakpoints | [`--input`] [`--pid`] `--out` `--expected-sha256` [`--argv-json`] [`--seconds`] [`--max-events`] [`--memory-budget-mib`] [`--allow-execution`] [`--allow-probes`] [`--probes`] [`--interactive`] |
| `native-analysis debug-control` | Send 1 command to a running debugger session | `--session` `--action pause, continue, step, registers, read-memory, stop` [`--address`] [`--size`] |
| `native-analysis inspect-artifact` | Inspect an .exe, .dll, ZIP, ELF or WASM file without running it | `--input` `--out` [`--hash-members`] |
| `native-analysis correlate-runtime` | Match the addresses of a trace to the functions Ghidra found | `--trace` `--database` `--out` |
| `native-analysis live-snapshot` | Read memory of a running 64-bit program | `--pid` `--out` `--expected-sha256` [`--read`] [`--thread-tls`] [`--tls-slot`] [`--tls-offset`] |
| `native-analysis analyze` |  | `--input` `--out` [`--workers`] [`--threads-per-worker`] [`--cache`] [`--capstone-wheel`] [`--max-functions`] [`--refresh-cache`] [`--memory-budget-mib`] [`--allow-oversubscription`] |
| `native-analysis compare` |  | `--left` `--right` `--out` |
| `native-analysis bsp-lumps` | Lump directory of a BSP with the external .bsp_lump file sizes next to the header sizes | `--input` [`--out`] [`--text`] |
| `native-analysis ghidra` |  | `--input` `--out` `--ghidra-home` [`--threads`] [`--function-timeout`] [`--max-functions`] [`--deadline`] [`--memory-budget-mib`] [`--allow-oversubscription`] [`--resume`] [`--reuse-analysis`] [`--select-functions`] [`--inventory-only`] [`--type-profile`] [`--session-queue`] |
| `native-analysis rtti` |  | `--input` `--out` [`--class`] [`--vtable-slots`] |
| `native-analysis focus` | Find the code that uses a text; --expected-sha256 is optional here | `--input` `--out` `--text` [`--expected-sha256`] [`--capstone-wheel`] [`--threads`] [`--exact`] [`--names`] |
| `native-analysis focus-rva` | Find the code and data that use an address (RVA or virtual address) | `--input` `--out` `--rva` `--expected-sha256` [`--capstone-wheel`] [`--threads`] [`--all-rip-memory`] [`--names`] |
| `native-analysis disassemble` |  | `--input` `--out` `--rva` [`--bytes`] [`--function`] `--expected-sha256` [`--capstone-wheel`] |
| `native-analysis read-data` |  | `--input` `--out` `--rva` `--bytes` `--expected-sha256` |
| `native-analysis shader-container` |  | `--input` [`--out`] [`--max-programs`] [`--bytecode-bytes`] [`--resource-name`] [`--texture3d`] [`--list`] [`--float-value`] |
| `native-analysis focus-immediate` |  | `--input` `--out` `--value` [`--and-value`] `--expected-sha256` [`--capstone-wheel`] |
| `native-analysis pointer-refs` |  | `--input` `--out` `--value` `--expected-sha256` |
| `native-analysis merge-retry` |  | `--base` `--retry` `--out` |

## native-audit

| Action | What it does | Values |
|---|---|---|
| `native-audit` | Read-only, hash-bound batch native disassembly and feature-gap audit. | [`--plan`] `--out` [`--decode-worker`] [`--decoder-dir`] [`--workers`] [`--capstone-wheel`] |

## packing

| Action | What it does | Values | In the window |
|---|---|---|---|
| `packing` | Original Asset Packing Tool backend | `ACTION: new, add, open, save, discover, validate, build` `--state` [`--request`] | RePackage: The open package |

## particles

| Action | What it does | Values | In the window |
|---|---|---|---|
| `particles inspect` | Parse PCFs to typed, hash-bound particle JSON | `--input` `--out` [`--workers`] [`--executor auto, thread, process`] | No |
| `particles native-fields` | Recover pinned native particle field descriptors without executing target code | `--binary` `--sha256` `--field` `--work-dir` `--capstone-wheel` [`--workers`] `--out` | No |
| `particles census` | Measure conversion coverage across every PCF definition and name variant | `--manifest` `--out` [`--workers`] [`--executor auto, thread, process`] | No |
| `particles dependencies` | Inventory material, model and fallback dependencies of compiled effects | `--manifest` `--out` | No |
| `particles model-events` | Discover particle references in original Source model animation events | `--manifest` `--model` [`--workers`] `--out` | No |
| `particles link-events` | Relink validated S3 animation particle events to compiled effect names | `--manifest` [`--native-reference`] `--project` `--out` | No |
| `particles pack` | Pack an explicit compiled EFCT JSON manifest into an S3 RPAK | `--manifest` `--out` [`--cache`] [`--renew-cache`] | No |
| `particles validate` | Batch validate EFCT packages and refresh verified baselines | `--rpak` [`--expected-manifest`] `--out` [`--cache`] [`--renew-cache`] [`--workers`] | No |
| `particles compile-operators` | Compile verified operator families and rank all remaining mappings | `--manifest` `--out` | No |
| `particles convert` | Compile complete supported PCF systems to EFCT packing JSON | `--manifest` `--out` [`--system`] [`--namespace`] [`--render-routes`] [`--material-profiles`] | No |
| `particles source-map` | Prepare source-linked selective private effects and safe entity translation candidates | `--bootstrap` `--compiled-effects` `--material-isolation` [`--model-bindings`] [`--shared-provider-receipt`] [`--additional-material-isolation`] `--out` | No |
| `particles source-map-providers` | Use native EFCT/dependency and level-init precache planning for an authored private particle bundle | `--bundle` `--map-name` [`--mod-id`] `--out` | No |
| `particles source-map-bootstrap` | Compose admitted source-linked particles with an existing environment/bootstrap entity sidecar | `--bootstrap` `--bundle` `--readiness` `--out` | No |
| `particles port` | Convert PCFs to a mod with the effects and the materials and models that they draw | `--input` `--out` [`--system`] [`--game`] [`--namespace`] [`--workers`] | ReIgnite: File, Open PCF of Titanfall 2 |
| `particles compare` | Compare PCF serialization with native EFCT records in parallel | `--manifest` `--reference` `--out` [`--workers`] [`--executor auto, thread, process`] | No |

## pipeline

| Action | What it does | Values |
|---|---|---|
| `pipeline plan` |  | `--input` `--steps` `--output-root` `--out` |
| `pipeline` |  | `--workflow` [`--workers`] [`--timeout`] [`--cache-mode auto, off, refresh`] |
| `pipeline inspect` |  | `--input` |
| `pipeline resources` |  | [`--gpu`] |

## plugin-scaffold

| Action | What it does | Values |
|---|---|---|
| `plugin-scaffold features` | What a new plugin can start with |  |
| `plugin-scaffold new` | Create a plugin project | `--name` `--out` `--features` [`--game`] |
| `plugin-scaffold build` | Build a plugin project | `FOLDER` [`--sdk`] [`--game`] |

## plugins

| Action | What it does | Values |
|---|---|---|
| `plugins list` | List the plugins the game loads | [`--game`] [`--backup on, off`] |
| `plugins install` | Install plugin DLLs | [`--game`] [`--backup on, off`] `PLUGINS` |
| `plugins remove` | Remove plugins RUT installed and put back the files they replaced | [`--game`] [`--backup on, off`] `PLUGINS` |
| `plugins history` | Plugin changes that can be rolled back | [`--game`] [`--backup on, off`] |
| `plugins rollback` | Undo a plugin change | [`--game`] [`--backup on, off`] `--transaction` |
| `plugins restore` | Put back the files RUT did not write that a change without a backup replaced | [`--game`] [`--backup on, off`] `--transaction` |
| `plugins delete-backup` | Delete the backup of a plugin change | [`--game`] [`--backup on, off`] `--transaction` |
| `plugins compress-backups` | Compress the backups that are not yet, and delete those that nothing can use any more | [`--game`] [`--backup on, off`] |
| `plugins voices` | Add the voice lines of installed plugins from Titanfall 2 | [`--game`] [`--backup on, off`] `PLUGINS` [`--source`] |
| `plugins build` | Compile plugins that come with RUT as source, without installing them | [`--game`] [`--backup on, off`] `PLUGINS` [`--sdk-source`] [`--msvc-root`] [`--windows-sdk-root`] |
| `plugins settings` | Change the settings a plugin keeps in the game | [`--game`] [`--backup on, off`] `PLUGINS` |
| `plugins parts` | Switch parts of an installed pack on or off | [`--game`] [`--backup on, off`] `PLUGINS` |

## porting

| Action | What it does | Values | In the window |
|---|---|---|---|
| `porting weapon` | Port a weapon config, original UI/mod bindings and shared runtime with converted assets | `--request` `--output` [`--verbose`] [`--json`] | No |
| `porting privatize` | Assign private GUIDs to a complete normalized S3 package graph without reconversion | `--package` [`--manifest`] `--namespace` [`--route-overrides`] `--output` [`--json`] [`--verbose`] | No |
| `porting compare-textures` | Batch native source/target decoded RGBA, alpha and metadata comparison | `--request` `--output` `--cache` [`--deps`] [`--repak`] [`--json`] [`--verbose`] | No |
| `porting inspect` | Detect asset types and versions without converting any files | [`INPUTS`] [`--request`] [`--model-workers`] [`--model-executor process, thread, serial`] [`--model-collision-map`] [`--model-surface-manifest`] [`--model-surface-cache`] [`--model-source-surface-manifest`] [`--model-source-surface-cache`] [`--model-collision-tolerance`] [`--target apex-s3`] [`--source-package`] [`--target-package`] [`--physics omit, preserve, map`] [`--material-policy compatible, strict`] [`--keep-material-names`] [`--source-materials-only`] [`--vmt-draw-family rgdp, rgdc, rgdu, wldu, sknp`] [`--particle-types`] [`--runtime-proxy-contract sknp-optic-charge-v1, sknp-charge-v1, beacon-heat-phase-v1, rgdp-sonar-tint-v1, sknp-lstar-heat-v1, rgdu-projected-impact-v1, sknp-damage-arrow-v1, sknp-camera-monitor-v1`] [`--no-deduplicate`] [`--skip-texture-comparison`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | No |
| `porting plan` | Detect asset types and versions without converting any files | [`INPUTS`] [`--request`] [`--save`] [`--model-workers`] [`--model-executor process, thread, serial`] [`--model-collision-map`] [`--model-surface-manifest`] [`--model-surface-cache`] [`--model-source-surface-manifest`] [`--model-source-surface-cache`] [`--model-collision-tolerance`] [`--target apex-s3`] [`--source-package`] [`--target-package`] [`--physics omit, preserve, map`] [`--material-policy compatible, strict`] [`--keep-material-names`] [`--source-materials-only`] [`--vmt-draw-family rgdp, rgdc, rgdu, wldu, sknp`] [`--particle-types`] [`--runtime-proxy-contract sknp-optic-charge-v1, sknp-charge-v1, beacon-heat-phase-v1, rgdp-sonar-tint-v1, sknp-lstar-heat-v1, rgdu-projected-impact-v1, sknp-damage-arrow-v1, sknp-camera-monitor-v1`] [`--no-deduplicate`] [`--skip-texture-comparison`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | RePort: Packages |
| `porting port` | Convert and validate selected inputs, optionally packing an RPAK | [`--events`] [`INPUTS`] [`--request`] [`--plan`] `--output` [`--name`] [`--pack`] [`--merged-later`] [`--check-inputs`] [`--work-cache`] [`--map-material-fallback`] [`--camo-list`] [`--reuse-animation-project`] [`--allow-external`] [`--model-workers`] [`--model-executor process, thread, serial`] [`--model-collision-map`] [`--model-surface-manifest`] [`--model-surface-cache`] [`--model-source-surface-manifest`] [`--model-source-surface-cache`] [`--model-collision-tolerance`] [`--target apex-s3`] [`--source-package`] [`--target-package`] [`--physics omit, preserve, map`] [`--material-policy compatible, strict`] [`--keep-material-names`] [`--source-materials-only`] [`--vmt-draw-family rgdp, rgdc, rgdu, wldu, sknp`] [`--particle-types`] [`--runtime-proxy-contract sknp-optic-charge-v1, sknp-charge-v1, beacon-heat-phase-v1, rgdp-sonar-tint-v1, sknp-lstar-heat-v1, rgdu-projected-impact-v1, sknp-damage-arrow-v1, sknp-camera-monitor-v1`] [`--no-deduplicate`] [`--skip-texture-comparison`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] [`--no-sounds`] | RePort: Packages |
| `porting sounds` | Find or export the sounds that existing RPAKs and script folders use and Season 3 lacks | `INPUTS` `--name` `--output` [`--game`] [`--source-game`] [`--report-only`] [`--verbose`] [`--json`] | No |
| `porting recolor` | Make an extra skin for Source models from the colors of other materials, as a rules file says | `RULES` `--source` [`--variant`] `--output` [`--json`] | No |
| `porting validate` | Validate target-native loose files, a build manifest, or an RPAK | [`INPUTS`] [`--rpak`] [`--manifest`] [`--report-dir`] [`--model-workers`] [`--model-executor process, thread, serial`] [`--model-collision-map`] [`--model-surface-manifest`] [`--model-surface-cache`] [`--model-source-surface-manifest`] [`--model-source-surface-cache`] [`--model-collision-tolerance`] [`--target apex-s3`] [`--source-package`] [`--target-package`] [`--physics omit, preserve, map`] [`--material-policy compatible, strict`] [`--keep-material-names`] [`--source-materials-only`] [`--vmt-draw-family rgdp, rgdc, rgdu, wldu, sknp`] [`--particle-types`] [`--runtime-proxy-contract sknp-optic-charge-v1, sknp-charge-v1, beacon-heat-phase-v1, rgdp-sonar-tint-v1, sknp-lstar-heat-v1, rgdu-projected-impact-v1, sknp-damage-arrow-v1, sknp-camera-monitor-v1`] [`--no-deduplicate`] [`--skip-texture-comparison`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | RePort: Packages |
| `porting pack` | Pack and validate an existing output manifest without reconverting assets | `--manifest` [`--output`] [`--report-dir`] [`--allow-external`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | RePort: Packages |
| `porting merge` | Merge converted S3 build manifests, deduplicate, optionally pack and validate one RPAK | `MANIFESTS` `--output` [`--name`] [`--link`] [`--pack`] [`--no-deduplicate`] [`--allow-external`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | No |
| `porting extract` | Export selected ReSource ReSearch package assets without converting them | `--request` `--output` [`--model-workers`] [`--model-executor process, thread, serial`] [`--model-collision-map`] [`--model-surface-manifest`] [`--model-surface-cache`] [`--model-source-surface-manifest`] [`--model-source-surface-cache`] [`--model-collision-tolerance`] [`--target apex-s3`] [`--source-package`] [`--target-package`] [`--physics omit, preserve, map`] [`--material-policy compatible, strict`] [`--keep-material-names`] [`--source-materials-only`] [`--vmt-draw-family rgdp, rgdc, rgdu, wldu, sknp`] [`--particle-types`] [`--runtime-proxy-contract sknp-optic-charge-v1, sknp-charge-v1, beacon-heat-phase-v1, rgdp-sonar-tint-v1, sknp-lstar-heat-v1, rgdu-projected-impact-v1, sknp-damage-arrow-v1, sknp-camera-monitor-v1`] [`--no-deduplicate`] [`--skip-texture-comparison`] [`--deps`] [`--repak`] [`--json`] [`--verbose`] | No |
| `porting dependencies` | List external tools and their configured paths | [`--deps`] [`--repak`] [`--json`] [`--verbose`] | RePort: Packages |
| `porting capabilities` | List supported targets, formats, and automation commands | [`--json`] [`--verbose`] | No |

## project

| Action | What it does | Values |
|---|---|---|
| `project init` |  | [`--file`] [`--name`] |
| `project import` |  | [`--file`] [`--input`] [`PATHS`] |
| `project inspect` |  | [`--file`] |
| `project refresh` |  | [`--file`] |
| `project bindings` |  | [`--file`] `--artifact` `--tool` [`--action`] |
| `project record` |  | [`--file`] [`--input`] [`--module`] [`--action`] [`--request`] [`--output`] [`--exit-code`] |
| `project adopt` |  | [`--file`] `--artifact` |
| `project relink` |  | [`--file`] `--artifact` `--from` `--to` |
| `project workflow-plan` |  | [`--file`] `--input` `--steps` `--output-root` `--out` |
| `project workflow-run` |  | [`--file`] `--workflow` [`--workers`] [`--timeout`] |

## prop-data

| Action | What it does | Values |
|---|---|---|
| `prop-data schema` | keys, choices and interactions, with the classes of a game | [`--game`] |
| `prop-data read` | read and explain the settings of a QC or model | [`--game`] `SOURCE` [`--phy`] |
| `prop-data write` | write changed settings to a new QC | [`--game`] `SOURCE` [`--phy`] `--settings` `--output` |

## rearmory

| Action | What it does | Values |
|---|---|---|
| `rearmory load` | Weapon document: entries, inherited values, mods, references, raw text. | `SOURCE` [`--folder`] [`--scripts`] [`--engine`] [`--apply`] [`--localization`] [`--language`] [`--section`] |
| `rearmory stats` | Derived stats, falloff curves and stat bars with mods applied. | `SOURCE` [`--folder`] [`--apply`] [`--profile`] [`--corpus`] [`--localization`] [`--language`] [`--section`] |
| `rearmory schema` | Derive the key schema from weapon configurations. | `INPUTS` [`--engine`] |
| `rearmory edit` | Edit by node path, preserving all other bytes. | `SOURCE` [`--output`] [`--in-place`] [`--ops`] [`--set`] [`--remove`] [`--block`] [`--route`] |
| `rearmory write-text` | Save raw weapon file text after a parse check. | `SOURCE` `--text-file` [`--output`] [`--in-place`] |
| `rearmory revert` | Put the weapon file back, byte for byte, as it was before the first edit. | `SOURCE` |
| `rearmory diff` | Compare two weapon configurations. | `BEFORE` `AFTER` |
| `rearmory validate` | Check references, #base files, engine keys and mod operators. | `SOURCE` [`--folder`] [`--scripts`] [`--root`] [`--index`] [`--corpus`] [`--engine`] |
| `rearmory import` | Import a Titanfall 2 weapon into a new ReArmory project. | `CONFIG` `--project` [`--folder`] [`--scripts`] [`--namespace`] [`--weapon`] [`--source-profile`] |
| `rearmory new` | Create a project with an empty WeaponData configuration. | `--project` `--weapon` [`--namespace`] |
| `rearmory duplicate` | Copy a project under a new weapon name. | `PROJECT` `--to` `--weapon` [`--namespace`] |
| `rearmory workspace` | List ReArmory projects and every existing weapon configuration (loose, mod folders, VPKs) in a workspace folder and source folders. | `FOLDER` [`--localization`] [`--language`] [`--source`] [`--cache`] [`--no-installed`] [`--exclude`] [`--progress`] [`--snapshot`] |
| `rearmory project` | Show a project; optionally merge weapon port request fields. | `PROJECT` [`--merge-request`] |
| `rearmory export` | Export a project to an installable mod through the weapon port. | `PROJECT` `--output` [`--game`] |
| `rearmory table` | Read and check a weapon table: patterns, damage, impacts, status effects, ammo. | [`SOURCE`] [`--table blast, viewkick, damage, damage_flags, impact, status, ammo_pool, cooldown, ammo_suck`] [`--record`] [`--game`] |
| `rearmory table-edit` | Edit the project's copy of a weapon table. | `PROJECT` `--table blast, viewkick, damage, damage_flags, impact, status, ammo_pool, cooldown, ammo_suck` [`--game`] `--ops` |
| `rearmory reload` | Commands that make a running game read a table again. | `--table blast, viewkick, damage, damage_flags, impact, status, ammo_pool, cooldown, ammo_suck` [`--send`] |

## reconnect

| Action | What it does | Values |
|---|---|---|
| `reconnect` | ReConnect prompt authoring (S3 / R5Valkyrie) | `ACTION: new, generate, validate, export, install, import-map` [`--doc`] [`--out`] [`--mod`] [`--game`] [`--map`] [`--evidence`] |

## redeploy

| Action | What it does | Values |
|---|---|---|
| `redeploy locate` | Print the game folder ReDeploy would use | [`--game`] [`--backup on, off`] [`--profile`] |
| `redeploy scan` | List installed mods, ownership, conflicts and residency | [`--game`] [`--verify`] [`--files`] [`--backup on, off`] [`--profile`] |
| `redeploy inspect` | One mod with its files and conflicts | [`--game`] `--mod` [`--verify`] [`--backup on, off`] [`--profile`] |
| `redeploy conflicts` | Only the conflicts between mods | [`--game`] [`--backup on, off`] [`--profile`] |
| `redeploy images` | Image names that are in more than 1 atlas of the enabled mods and the game: these hang the game when it closes | [`--game`] [`--backup on, off`] [`--profile`] |
| `redeploy missing` | Assets that the enabled mods name or need and that neither they nor this game have, and those the game loads for some maps only. | [`--game`] [`--built`] [`--backup on, off`] [`--profile`] |
| `redeploy map` | Write a page with every installed mod and plugin: what it does, what it needs and what could go. | [`--game`] `--output` [`--notes`] [`--backup on, off`] [`--profile`] |
| `redeploy enable` | Enable a mod in mods/mods.vdf | [`--game`] `--mod` [`--backup on, off`] [`--profile`] |
| `redeploy disable` | Disable a mod in mods/mods.vdf | [`--game`] `--mod` [`--force`] [`--backup on, off`] [`--profile`] |
| `redeploy remove` | Take a mod out of the game | [`--game`] `--mod` [`--backup on, off`] [`--profile`] |
| `redeploy prefer` | Let a mod win the files it shares with other mods | [`--game`] `--mod` `--over` [`--backup on, off`] [`--profile`] |
| `redeploy history` | ReDeploy transactions that can be rolled back | [`--game`] [`--backup on, off`] [`--profile`] |
| `redeploy rollback` | Restore the files changed by a transaction | [`--game`] `--transaction` [`--backup on, off`] [`--profile`] |
| `redeploy restore` | Put back the files RUT did not write that a transaction without a backup replaced | [`--game`] `--transaction` [`--backup on, off`] [`--profile`] |
| `redeploy delete-backup` | Delete the backup of a transaction | [`--game`] `--transaction` [`--backup on, off`] [`--profile`] |
| `redeploy compress-backups` | Compress the backups that are not yet, and delete those that nothing can use any more | [`--game`] [`--backup on, off`] [`--profile`] |
| `redeploy install` | Copy a mod folder or an export (game overlay) folder into the game, journaled, then enable it | [`--game`] `--source` [`--folder`] [`--replace`] [`--other-mods update, keep`] [`--assets-only`] [`--take-over`] [`--no-enable`] [`--dry-run`] [`--merge-later`] [`--backup on, off`] [`--profile`] |
| `redeploy merge` | Rebuild the generated mod that combines files several enabled mods override | [`--game`] [`--dry-run`] [`--when-older`] [`--backup on, off`] [`--profile`] |
| `redeploy pack` | Make 1 mod of the installed mods that belong together (packs). | [`--game`] [`--pack`] [`--dry-run`] [`--backup on, off`] [`--profile`] |
| `redeploy unpack` | Make separate mods of the packs again | [`--game`] [`--pack`] [`--dry-run`] [`--backup on, off`] [`--profile`] |

## relocalize

| Action | What it does | Values |
|---|---|---|
| `relocalize load` | Load sources and report format, encoding and entries | `PATHS` [`--entries`] |
| `relocalize compare` | Compare languages against a reference language | `PATHS` [`--reference`] |
| `relocalize merge` | Merge sources of 1 language with conflict reporting | `PATHS` [`--language`] [`--prefer last, first`] [`--out`] [`--pick`] [`--value`] [`--resolutions`] |
| `relocalize edit` | Set or remove entries and write a new file | `FILE` [`--set`] [`--remove`] [`--edits`] `--out` |
| `relocalize refs` | Find "#TOKEN" references in scripts/RUI data missing from each language | `PATHS` `--scan` |
| `relocalize glyphs` | Find characters the target fonts cannot draw | `PATHS` `--font` [`--language`] |
| `relocalize check` | compare + refs + glyphs in 1 report | `PATHS` [`--reference`] [`--scan`] [`--font`] [`--language`] |

## resync

| Action | What it does | Values |
|---|---|---|
| `resync schema` | types, scopes, slots and limits |  |
| `resync new` | write an example definition | `--id` `--output` |
| `resync scan` | count what the game and its enabled mods register | [`--game`] [`--define`] [`--rows`] |
| `resync validate` | check a definition | `DEFINITION` [`--game`] |
| `resync generate` | write the scripts of a definition | `DEFINITION` [`--game`] `--output` [`--script-only`] |

## rui

| Action | What it does | Values | In the window |
|---|---|---|---|
| `rui convert-retail` | Convert retail v30 layouts and callbacks to S3 v39 without widget-specific rules | `PATH` [`--target`] [`--callback`] [`--mode universal, counterpart`] [`--asset`] [`--all`] [`--image`] [`--on-mesh`] [`--resource`] [`--target-resource`] [`--name`] `--output` | No |
| `rui inspect` | Inspect an RSX RUI layout export (.txt or .cpp) | `PATH` | ReInterface: Game RUI, Tools |
| `rui jobs` | Check raw Season 3 v39 render-job records | `PATH` [`--count`] | ReInterface: Game RUI, Tools |
| `rui decompile` | Extract a classic Season 3 v39 RUI layout | `PATH` `--output` [`--decoder`] [`--reference-text`] [`--rsx-text`] [`--asset`] | ReInterface: Game RUI, the open RUI |
| `rui list` | List classic v39 widget names and GUIDs in an RPAK | `PATH` [`--decoder`] | ReInterface: Game RUI, the open RUI |
| `rui export-script` | Export S3 VScript for the native project placement | `PATH` `--output` | ReInterface: Game RUI, the open RUI |
| `rui export-callback-template` | Export an S3 native C++ callback template | `--output` | ReInterface: Game RUI, the open RUI |
| `rui recompile` | Rebuild the extracted native control as an RPAK | `PATH` `--output` [`--image-defaults-json`] | ReInterface: Game RUI, Tools |
| `rui bundle` | Build a Season 3 UI RPAK with its custom dependencies | `PATH` `--output` [`--dependency`] [`--callback`] [`--private-name`] [`--callback-source`] [`--image`] [`--anchor-job`] [`--image-canvas`] [`--image-style textured, basic-image`] [`--opacity`] [`--image-defaults-json`] [`--animate-first-image`] [`--image-layer-draft`] | ReInterface: Game RUI, the open RUI |
| `rui decompile-batch` | Extract every classic v39 asset in a package | `PATH` [`--workers`] `--output` [`--decoder`] | ReInterface: Game RUI, Tools |
| `rui recompile-batch` | Rebuild each extracted project as a separate RPAK | `PATH` [`--workers`] `--output` | ReInterface: Game RUI, Tools |
| `rui validate-batch` | Rebuild and compare every classic v39 asset offline | `PATH` [`--workers`] [`--decoder`] | ReInterface: Game RUI, Tools |
| `rui preview-bindings` | Resolve resources for an existing classic v39 control.json | `PATH` [`--arguments-json`] [`--no-numeric-samples`] [`--sample-numbers-json`] [`--counter-samples-json`] [`--draft-defaults-json`] [`--game-times-json`] | ReInterface: Game RUI, the open RUI |
| `rui preview-live` | Capture typed state from the visible native RUI in a running local game | `PATH` [`--pid`] [`--scene`] | ReInterface: Game RUI, the open RUI |

## rui-project

| Action | What it does | Values |
|---|---|---|
| `rui-project` |  | `ACTION: new, inspect, validate, preview` [`--input`] [`--output`] [`--values`] |

## runtime-diagnostics

| Action | What it does | Values | In the window |
|---|---|---|---|
| `runtime-diagnostics build` | Compile retained sources without installing | [`--component graphics, cpu, capacity, all`] [`--sdk-source`] [`--msvc-root`] [`--windows-sdk-root`] [`--windows-sdk-version`] [`--out`] | ReDeploy: Plugins, the row and ticket of a plugin |
| `runtime-diagnostics install` | Explicitly install built DLLs; never launch or stop a game | [`--component graphics, cpu, capacity, all`] [`--game apex, tf2, r5reloaded, r5r, r5valkyrie, r5v`] [`--game-root`] [`--build-dir`] | ReDeploy: Plugins, the row and ticket of a plugin |
| `runtime-diagnostics inspect` | Read a capture locally | `CAPTURE` | ReEngineer: Runtime, Read a capture |
| `runtime-diagnostics report` | Read a capture locally and generate a report | `CAPTURE` | ReEngineer: Runtime, Read a capture |
| `runtime-diagnostics screenshot` | Save 1 picture or a series from the running game | [`--game apex, tf2, r5reloaded, r5r, r5valkyrie, r5v`] [`--game-root`] [`--count`] [`--interval-ms`] [`--delay-ms`] [`--output`] [`--sheet`] [`--timeout`] [`--columns`] [`--tile-width`] | No |
| `runtime-diagnostics step-pictures` | Save a picture at each step that a running test writes into its log | [`--game apex, tf2, r5reloaded, r5r, r5valkyrie, r5v`] [`--game-root`] `--log` `--pattern` `--output` [`--quiet`] | No |
| `runtime-diagnostics contact-sheet` | Put the pictures of a folder on 1 page | `PICTURES` [`--output`] [`--build-dir`] [`--columns`] [`--tile-width`] | No |
| `runtime-diagnostics settings` | Read or update persisted game capture settings | [`--game apex, tf2, r5reloaded, r5r, r5valkyrie, r5v`] [`--game-root`] [`--component graphics, cpu`] [`--set`] | ReDeploy: Plugins, the row and ticket of a plugin |
| `runtime-diagnostics status` | Compare staged and installed DLL hashes without touching a process | [`--game apex, tf2, r5reloaded, r5r, r5valkyrie, r5v`] [`--game-root`] | ReDeploy: Plugins, the row and ticket of a plugin |
| `runtime-diagnostics sdk-accessor` | Inspect or export the authoritative tracker pool SDK source repair; never edits the SDK | `--sdk-source` [`--expected-sha256`] [`--output`] | ReEngineer: Runtime, Export the SDK pak repair |
| `runtime-diagnostics configure` | Persist local build dependency paths | [`--sdk-source`] [`--msvc-root`] [`--windows-sdk-root`] [`--windows-sdk-version`] | ReDeploy: Plugins, the row and ticket of a plugin |
| `runtime-diagnostics games` | List the running games with folder, map and state | [`--game-root`] [`--json`] | No |
| `runtime-diagnostics start` | Start a game on a map and wait until it can be played | [`--game-root`] [`--json`] [`--timeout`] [`--map`] [`--arguments`] [`--only-arguments`] [`--executable`] [`--apart`] [`--background`] [`--follow`] [`--go-on`] [`--no-check`] [`--repair-time`] [`--all`] [`--expect-error`] [`--tag`] [`--gather`] [`--together`] [`--mod`] [`--without-mod`] [`--hang-seconds`] [`--watch`] [`--learn`] [`--holder`] [`--wait-free`] | No |
| `runtime-diagnostics check` | Check the scripts of the mods that are on, without a game | [`--game-root`] [`--json`] [`--mod`] [`--without-mod`] [`--all`] [`--compile`] [`--holder`] | No |
| `runtime-diagnostics hold` | Hold a game folder while you change files in it, or show who holds it | [`--game-root`] [`--json`] [`--holder`] [`--wait-free`] [`--process`] | No |
| `runtime-diagnostics release` | End your hold of a game folder | [`--game-root`] [`--json`] `--holder` | No |
| `runtime-diagnostics notices` | Change what a follower of the running game tells besides the errors, or show it | [`--game-root`] [`--json`] [`--timeout`] [`--tag`] [`--without`] [`--clear`] [`--expect-error`] [`--holder`] [`--anyway`] | No |
| `runtime-diagnostics stop` | Close a game that start has started and put its settings back | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] | No |
| `runtime-diagnostics read` | Read, follow or wait for lines of the running game | [`--game-root`] [`--json`] [`--timeout`] [`--job`] [`--since`] [`--reader`] [`--follow`] [`--hang-seconds`] [`--watch`] [`--learn`] [`--until-error`] [`--next-start`] [`--holder`] [`--process`] [`--wait`] [`--wait-pattern`] [`--tag`] [`--gather`] [`--together`] [`--all`] [`--contains`] [`--pattern`] [`--without`] [`--kind`] [`--side server, client, ui, engine`] [`--log`] [`--last`] [`--errors`] | No |
| `runtime-diagnostics send` | Send console commands and get at once what the game printed because of them | [`--game-root`] [`--json`] [`--timeout`] `COMMANDS` [`--expect-error`] [`--holder`] [`--anyway`] [`--tag`] [`--listen`] [`--until`] [`--until-pattern`] [`--expect`] [`--pictures`] [`--before`] [`--delay`] [`--still`] [`--slow`] [`--area`] [`--tile-width`] [`--output`] [`--server-wait`] | No |
| `runtime-diagnostics reload` | Load script files or weapon files again without a new start of the game | [`--game-root`] [`--json`] [`--timeout`] [`--expect-error`] [`--holder`] [`--anyway`] `WHAT: level, ui, weapons` | No |
| `runtime-diagnostics commands` | Search the console commands and variables of the running game | [`--game-root`] [`--json`] [`--timeout`] [`TEXT`] [`--kind command, convar`] [`--flag unregistered, developmentonly, gamedll, clientdll, hidden, protected, sponly, archive, notify, userinfo, printableonly, unlogged, never_as_string, replicated, cheat, ss, demo, dontrecord, ss_added, release, reload_materials, reload_textures, not_connected, material_system_thread, archive_playerprofile, accessible_from_threads, studio_system, server_frame_thread, server_can_execute, server_cannot_query, clientcmd_can_execute, platform_system`] [`--changed`] | No |
| `runtime-diagnostics convar` | Read, set and restore console variables | [`--game-root`] [`--json`] [`--timeout`] [`NAMES`] [`--set`] [`--restore`] [`--holder`] [`--anyway`] | No |
| `runtime-diagnostics script` | Run script code in the running game and get its value or error | [`--game-root`] [`--json`] [`--timeout`] [`CODE`] [`--file`] [`--side server, client, ui`] [`--expect-error`] [`--holder`] [`--anyway`] [`--tag`] [`--listen`] [`--until`] [`--until-pattern`] [`--expect`] [`--pictures`] [`--before`] [`--delay`] [`--still`] [`--slow`] [`--area`] [`--tile-width`] [`--output`] [`--mode auto, value, body, plain`] | No |
| `runtime-diagnostics stacks` | Where every thread of the running game is, with the names of the functions: for a game that hangs | [`--game-root`] [`--json`] [`--holder`] [`--anyway`] [`--thread`] [`--frames`] | No |
| `runtime-diagnostics hang` | Let the running game hang for a while, to test the notice of it | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] `SECONDS` [`--part main, server`] [`--works`] | No |
| `runtime-diagnostics now` | What is going on in the running game: state, the last events, and what it was doing when it hangs or has crashed | [`--game-root`] [`--json`] [`--timeout`] [`--seconds`] [`--lines`] | No |
| `runtime-diagnostics events` | What happened in the running game or its last start: damage, deaths, entities, weapons, script threads, signals, RPAKs, script errors and what plugins report | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] [`--list`] [`--kind`] [`--seconds`] [`--since`] [`--to`] [`--all`] [`--entity`] [`--mod`] [`--text`] [`--last`] [`--record`] [`--record-not`] [`--only`] | No |
| `runtime-diagnostics explain` | Everything about 1 name or entity: the script, weapon, level and RPAK files of the game and its mods that have it, its state and what happened to it | [`--game-root`] [`--json`] [`--timeout`] `NAME` [`--last`] | No |
| `runtime-diagnostics diff` | What changed between 2 moments: state, what came and is still there, what went, and the events counted | [`--game-root`] [`--json`] [`--timeout`] `FIRST` [`SECOND`] [`--last`] | No |
| `runtime-diagnostics watch` | Tell whoever follows the game when a value in script changes. | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] [`EXPRESSION`] [`--name`] [`--side server, client, ui`] [`--every`] [`--end`] | No |
| `runtime-diagnostics trace` | Record the calls of script functions with their arguments. | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] [`FUNCTIONS`] [`--listen`] [`--last`] | No |
| `runtime-diagnostics state` | Map, mode, game state and every player with position, view, health and weapon | [`--game-root`] [`--json`] [`--timeout`] | No |
| `runtime-diagnostics entities` | List entities of the running level by class, name or distance | [`--game-root`] [`--json`] [`--timeout`] [`--class`] [`--name`] [`--script-name`] [`--index`] [`--near`] [`--radius`] [`--key`] [`--keys`] [`--first`] | No |
| `runtime-diagnostics` | Run several steps after each other: commands, script, waiting and pictures | [`--game-root`] [`--json`] [`--timeout`] [`--command`] [`--script`] [`--script-client`] [`--script-ui`] [`--set`] [`--restore`] [`--wait`] [`--wait-pattern`] [`--pause`] [`--pictures`] [`--go-on`] [`--expect-error`] [`--holder`] [`--anyway`] [`--save`] [`--output`] | No |
| `runtime-diagnostics record` | Show or save what was sent to the running game and what came back | [`--game-root`] [`--json`] [`--last`] [`--save`] | No |
| `runtime-diagnostics scenario` | Cause something in the game and measure each step it has to do, in its order and time. | [`--game-root`] [`--json`] [`--timeout`] [`--holder`] [`--anyway`] [`NAME`] [`--with`] [`--times`] [`--pause`] [`--learn`] | No |
| `runtime-diagnostics replay` | Play a saved test again and compare what every step gives | [`--game-root`] [`--json`] [`--timeout`] `TEST` [`--holder`] [`--anyway`] [`--exact`] [`--output`] | No |

## script-scaffold

| Action | What it does | Values |
|---|---|---|
| `script-scaffold list` | What can be created |  |
| `script-scaffold menu` | A new full screen menu: layout file, script and registration | `--mod` `--name` [`--title`] [`--id`] [`--author`] [`--game`] [`--open-from`] [`--open-button`] [`--dev-menu`] |
| `script-scaffold hud` | A RUI drawn on the HUD: script that creates it, fills its arguments and removes it | `--mod` `--name` [`--title`] [`--id`] [`--author`] [`--game`] [`--asset`] [`--project`] [`--bundle`] [`--surface cockpit, permanent, screen`] [`--sort`] [`--value`] [`--track`] |

## sequence

| Action | What it does | Values |
|---|---|---|
| `sequence` |  | `ACTION: new, inspect, validate, export, install, preview-data, schema` [`--game`] [`--input`] [`--output`] [`--out`] [`--name`] [`--fps`] [`--duration`] [`--evidence`] [`--code-constants`] [`--registry`] [`--locator-cache`] [`--no-locator`] [`--entities auto, never, always`] [`--game-root`] [`--project-dir`] [`--allow-errors`] |

## shader-design

| Action | What it does | Values | In the window |
|---|---|---|---|
| `shader-design features` | List the shader features in the designer library. |  | ReShader: The shader designer |
| `shader-design families` | List the shader families in the designer library. |  | ReShader: The shader designer |
| `shader-design compose` | Compose HLSL and the Uber layout from a shader design. | `SOURCE` `--output` [`--reference-abi`] | ReShader: The shader designer |

## shaders

| Action | What it does | Values | In the window |
|---|---|---|---|
| `shaders` | Convert a supported Titanfall 2 MSW to Season 3 shader bytecode. | `SHADER` [`--output`] [`--material-owner`] [`--target`] [`--inspect`] [`--workspace-reflection`] [`--repak`] [`--verify-retriever`] | RePort: Shaders |

## source-bloom

| Action | What it does | Values | In the window |
|---|---|---|---|
| `source-bloom build` |  | `--source-vcs` `--target-vcs` `--output-dir` | No |
| `source-bloom from-games` | Build the shader from the installed games | `--target-game` [`--source-game`] [`--profile`] `--output-dir` | ReShader: File, Titanfall 2 light for Season 3 |

## source-customization

| Action | What it does | Values |
|---|---|---|
| `source-customization palette` |  | `--source` `--output` |
| `source-customization model` |  | `--source` `--metadata` `--layers` `--namespace` `--output` |
| `source-customization material` |  | `--metadata` `--uber` `--shader` `--palette-guid` `--source-guid` `--layer` `--namespace` [`--colpass-metadata`] `--output` |

## source-exposure

| Action | What it does | Values | In the window |
|---|---|---|---|
| `source-exposure build` |  | `--source-dir` `--target-dir` `--output-dir` | No |
| `source-exposure from-games` | Build the pair from the installed games | `--target-game` [`--source-game`] [`--profile`] `--output-dir` | ReShader: File, Titanfall 2 light for Season 3 |

## studio

| Action | What it does | Values | In the window |
|---|---|---|---|
| `studio compile` | Builds a model for the game from a QC, SMD or DMX. | [`--target tf2, apex-s3, both`] `--out` [`--jobs`] [`--bvh render, collision, bones, none`] [`--bvh-file`] [`--collision-proxy box, kdop18, kdop26`] [`--collision-padding`] [`--collision-file`] [`--surface-list`] [`--animation-assets`] [`--outputs`] `INPUT` | ReMDL: The list of model tasks |
| `studio compile-rig` | Builds a Season 3 rig (RRIG) from a QC and its SMD files. | `--out` [`--jobs`] `INPUT` | ReMDL: The list of model tasks |
| `studio compile-animation` | Builds Season 3 sequences (RSEQ) and their rig (RRIG) from a QC and its SMD files. | `--out` [`--jobs`] `INPUT` | ReMDL: The list of model tasks |
| `studio append` | Builds a model with more meshes, rigs or animations added to its QC. | [`--target tf2, apex-s3, both`] `--out` [`--jobs`] [`--bvh render, collision, bones, none`] [`--bvh-file`] [`--collision-proxy box, kdop18, kdop26`] [`--collision-padding`] [`--collision-file`] [`--surface-list`] [`--animation-assets`] [`--outputs`] `INPUT` | ReMDL: Compile model, with models to append |
| `studio decompile` | Turns a game model into a QC with meshes, animations and collision you can edit. | `--out` [`--vg`] [`--modelname`] [`--definebone`] [`--jobs`] [`--mesh-only`] [`--phy`] [`--no-collision`] [`--no-bvh`] `INPUT` | ReMDL: The list of model tasks |
| `studio decompile-animation` | Turns a Season 3 sequence (RSEQ) into an SMD. | `--out` [`--rig`] `INPUT` | ReMDL: The list of model tasks |
| `studio collision-export` | Writes a model's collision as a mesh you can edit. | `--out` [`--phy`] `INPUT` | ReMDL: The list of model tasks |
| `studio collision-simplify` | Makes 1 simple hull around a model or mesh to use as collision. | `--out` [`--name`] [`--shape box, kdop18, kdop26`] [`--padding`] [`--vg`] `INPUT` | ReMDL: The list of model tasks |
| `studio bvh-mixed-create` | Makes 1 BVH recipe from 2 meshes, 1 with exact and 1 with packed positions. | `--out` [`--name`] [`--packed`] [`--bone`] [`--max-error`] `INPUT` | ReMDL: The list of model tasks |
| `studio bvh-export` | Writes the per-poly collision (BVH) of an RMDL as a mesh or JSON. | `--out` [`--json`] `INPUT` | ReMDL: The list of model tasks |
| `studio bvh-inspect` | Shows what is in the per-poly collision (BVH) of an RMDL. | `INPUT` | ReMDL: The list of model tasks |
| `studio ragdoll-create` | Makes joints and physics bodies from a mesh with bones, as a QCI for your QC. | `--out` [`--name`] [`--rig`] `INPUT` | ReMDL: The list of model tasks |
| `studio qc` | Writes a QC for a mesh, ready to compile. | `--out` [`--modelname`] [`--definebone`] [`--collision`] [`--mass`] `INPUT` | ReMDL: The list of model tasks |
| `studio sequence-create` | Makes a sequence from an animation, as a QCI for your QC. | `--out` [`--name`] [`--fps`] [`--loop`] [`--weightlist`] [`--activity`] [`--activity-weight`] [`--delta`] [`--predelta`] [`--subtract`] [`--subtract-frame`] [`--fadein`] [`--fadeout`] [`--frames-start`] [`--frames-end`] [`--reverse`] [`--events`] [`--modifiers`] [`--blend`] [`--pose-parameters`] [`--activity-id`] [`--layers`] [`--native`] [`--snap`] [`--autoplay`] [`--hidden`] [`--realtime`] [`--cycle-pose`] `INPUT` | ReMDL: The list of model tasks |
| `studio weightlist-create` | Makes a weight list: how strongly each bone follows a sequence. | `--out` [`--name`] `INPUT` | ReMDL: The list of model tasks |
| `studio bodygroup-create` | Makes a bodygroup from meshes that can be switched, as a QCI for your QC. | `--out` [`--name`] `INPUT` | ReMDL: The list of model tasks |
| `studio texturegroup-create` | Makes a texture group (skins) from a JSON list, as a QCI for your QC. | `--out` [`--name`] `INPUT` | ReMDL: The list of model tasks |
| `studio materials-create` | Makes the material lines for your QC from a JSON list. | `--out` [`--name`] `INPUT` | ReMDL: The list of model tasks |
| `studio model-metadata` | Lists the bodygroups, materials, bones and collision of a model. | [`--vg`] `INPUT` | ReMDL: The list of model tasks |
| `studio sequence-metadata` | Lists the events, weights and settings of the sequences in a file. | [`--rig`] `INPUT` | ReMDL: The list of model tasks |
| `studio -definebones` | Lists every bone as a $definebone line for a QC. | `INPUT` | ReMDL: The list of model tasks |
| `studio normalize-animation` | Rewrites animations in the form Season 3 plays, with their events and settings. | `--out` [`--rig`] [`--datapoint-mode reject, sampled`] [`--hierarchy-mode reject, valve2013-full-weight-sampled, valve2013-ramp-sampled`] `INPUT` | ReMDL: The list of model tasks |
| `studio physics-edit` | Changes the mass, damping, surface and joint limits of a model's physics. | `--out` [`--part`] [`--mass`] [`--damping`] [`--rotdamping`] [`--inertia`] [`--surface`] [`--joint`] [`--axis x, y, z`] [`--min`] [`--max`] [`--friction`] `INPUT` | ReMDL: The list of model tasks |
| `studio physics-inspect` | Lists the parts, joints and limits of a model's physics, and what is wrong in it. | [`--json`] `INPUT` | ReMDL: The list of model tasks |

## tf2port

| Action | What it does | Values |
|---|---|---|
| `tf2port locate` | Print the Titanfall 2 install RUT would use | [`--mod`] [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] |
| `tf2port sources` | List the source games with the folders RUT uses for each, and what is in them | [`--mod`] [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] [`--folder`] |
| `tf2port derive` | List the Titanfall 2 assets a mod needs, read from its paks | [`--mod`] [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] [`--requirements`] |
| `tf2port share` | Write a copy of a mod without its Titanfall 2 content, with the list of what it needs | `--mod` [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] [`--requirements`] `--out` [`--target-package`] |
| `tf2port check` | Is Titanfall 2 installed, what is present, what can be ported | `--mod` [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] |
| `tf2port port` | Port what a mod needs into a local mod folder | `--mod` [`--source-root`] [`--game`] [`--profile`] [`--work`] [`--cache`] `--out` [`--target-package`] [`--install`] [`--other-mods update, keep`] [`--dry-run`] |
