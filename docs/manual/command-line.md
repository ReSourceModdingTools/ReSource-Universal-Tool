# Command line

Everything that RUT converts, packs and installs also runs without its window, for scripts and for many files at once.

All commands with their options are in [the full list](lists/commands.md). It is made from the code of RUT.

## On this page

- [Call RUT](#call-rut)
- [Call the script](#call-the-script)
- [Projects and results](#projects-and-results)
- [Install the mods of RUT](#install-the-mods-of-rut)
- [Follow the jobs](#follow-the-jobs)
- [Clean up](#clean-up)
- [ReSync: networking scripts](#resync-networking-scripts)

## Call RUT

The program is `RUT/build/resource_universal.exe`. Without anything behind it, the window opens. With a command behind it, it runs the command in your terminal.

```text
resource_universal.exe help
resource_universal.exe setup --game "D:\Games\R5"
resource_universal.exe list "D:\Games\R5\paks\Win64\common.rpak" --type matl
resource_universal.exe redeploy scan
resource_universal.exe plugins --help
```

- A command is a group and, for most groups, an action: `redeploy scan`.
- `--help` after a group lists its actions. `--help` after an action explains its options.
- Put a path with spaces between quotes.
- `--game` in front of the group chooses the game for this 1 command: `resource_universal.exe --game r5r redeploy scan`. It takes `r5r` for R5 Reloaded, `r5v` for R5 Valkyrie, or a folder. Without it, the game chosen in the window counts. A command that has its own `--game` takes the same names there. The output names the game and its folder.
- `map-editor FILE`, and a .rpak, .vpk, .wav or .mbnk file alone, open the window with that file.

The built-in commands end with 0 when they worked, and with 2 when they refused the input or failed. The other groups end with 0 when they worked, and with another number when they did not.

## Call the script

4 groups are not in the program yet: `bundled`, `jobs`, `plugin-scaffold` and `script-scaffold`. Call them through the script that the window itself uses. Open a terminal in the folder `RUT`, and use the Python that comes with it:

```text
modules\ReAudition\audio_authoring\runtime\python.exe app\scripts\universal_worker.py jobs
```

In the examples below, `python` is that file or your own Python 3.12 or newer. The script also takes every group that the program passes on.

## Projects and results

- RUT writes what a command made into the project that is selected in the window, or into the default project in the workspace when none is.
- `--project FILE` before the group chooses another one: `resource_universal.exe --project mymod.resource-project.json porting model ...`
- RUT uses finished steps again. `--stage-cache off` behind the group makes everything new, and `--stage-cache refresh` also replaces what was kept.

## Install the mods of RUT

These are the mods of the "Add" list in ReDeploy. Their names for the command line are in [the list of mods](lists/bundled-mods.md), in the column ID.

```text
python app\scripts\universal_worker.py bundled list
python app\scripts\universal_worker.py bundled install tf2-weapons tf2-pilots
python app\scripts\universal_worker.py bundled remove tf2-pilots
```

| Option of `bundled install` | What it does |
|---|---|
| `--game GAME` | The game to install to, when it is not the chosen one: `r5r`, `r5v` or a folder |
| `--source tf2=FOLDER` | Where your files of Titanfall 2 are. `tf1=FOLDER` is for Titanfall 1. |
| `--update` | Make and install the named mods again |
| `--assets-only` | Update only the packages and sounds of mods that are installed |
| `--addition ID` | Install only what is missing, as a new mod with this ID |
| `--other-mods update` or `keep` | What to do with a mod that RUT did not make and that uses the same name. Without it, the command lists those mods and stops. |

For the same in the window, see [Mods that come with RUT](steps/bundled-mods.md).

## Follow the jobs

```text
python app\scripts\universal_worker.py jobs
python app\scripts\universal_worker.py jobs porting --log
python app\scripts\universal_worker.py jobs porting --report --last 5
```

`jobs` lists the running jobs and the last 10 that ended. `--last` changes that number. A word behind `jobs` shows only the jobs with that word in their name. `--log` prints the log of the newest one, and `--json` gives the list to another program.

`--report` shows where the time of these jobs went and what to repair first, for all of them together. It lists what the end of each job waited for, the largest wastes with their place in the code, work that was done twice, results that were kept or missed and why, and jobs that were held back. `--top` changes how many entries each list shows, and `--json` gives all of them.

Each job also leaves its own report in its log folder, as `report.txt` and `report.json`. To run without this recording, set `RUT_JOB_TRACE=0` first.

## Clean up

RUT removes old builds and old results by itself. These commands show and change that.

```text
resource_universal.exe cleanup status
resource_universal.exe cleanup prune
resource_universal.exe cleanup pin --path "D:\Work\build-12"
resource_universal.exe cleanup configure --keep-builds 4 --cache-gib 10
```

| Action | What it does |
|---|---|
| `status` | Shows what RUT keeps and the amounts that are set |
| `prune` | Removes now what is no longer needed |
| `pin` | Keeps a result for good. `unpin` ends that. |
| `configure` | Changes the amounts, or switches the clean up off with `--enabled false` |

| Amount | At first |
|---|---|
| `--keep-builds` | 2 |
| `--keep-failed` | 1 |
| `--failed-hours` | 24 |
| `--cache-gib` | 2 |
| `--min-free-gib` | 20 |

RUT deletes only folders that it made and marked itself.

## ReSync: networking scripts

ReSync writes the scripts for network variables, remote functions and client commands. It has no window yet, so it is used from the command line.

You list the names and types once, in a definition file. ReSync checks them, and writes scripts for the server, the client and the UI that fit together.

1. **Start with an example.** This writes a file with 1 variable of each common type, 2 remote functions and 1 client command. Change it to what your mod needs.

   ```text
   resource_universal.exe resync new --id my_mod --output my_mod.json
   ```

2. **See what is possible.** `resync schema` prints the types, the scopes and how many of each fit.
3. **See what is taken.** `resync scan` counts what the game and its enabled mods already register. `--rows` lists each one.
4. **Check your file.** With `--game`, ReSync adds what the game and its mods use, and says when it is too much or a name is taken.

   ```text
   resource_universal.exe resync validate my_mod.json --game
   ```

5. **Write the scripts.** ReSync writes a mod folder with `mod.vdf`, `scripts.rson` and the scripts. With `--script-only` it writes only the scripts, for a mod that you already have.

   ```text
   resource_universal.exe resync generate my_mod.json --output my_mod --game
   ```

6. **Add your own code.** The scripts for the server, the client and the UI hold 1 empty function for each remote function and command. Write your code there. ReSync writes these files once and never replaces them. When you add a name later, `missing_handlers` in the answer lists the functions that you still have to write.
7. **Install it.** Install the folder in ReDeploy, with "Mod folder". Every answer of ReSync is JSON with a `status`: `ok` or `error`.

The mod "ReSource Runtime Networking Framework" lets mods register network variables and remote functions. See [the list of mods](lists/bundled-mods.md).
