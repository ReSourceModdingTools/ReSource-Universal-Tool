# Test in a running game

RUT reads the log of a running Season 3 game as it comes, sends console commands and script code, and gives back what the game printed because of them. So you, or an AI agent, can look at an answer and decide the next step in the same game.

## The way to work

**1 command starts the game and follows it until it ends:**

```text
start --follow --holder my-name --map mp_testingsandbox --mod MyMod --tag "[mymod]" 2>&1
```

1. **Let it run on its own.** An AI agent runs it under its Monitor tool, so each line reaches it as a notice, without a question. A person uses a second window.
2. **Use the game with separate short commands**, such as `send`, `script`, `state` and `reload`. Do not put the whole test into 1 long batch: it hides every error until it ends.
3. **React to the notice.** A script error comes whole, with message, file, line and call stack. Correct the file, then `reload level`, in the same game.
4. **Close it with `stop`.** The follower ends with the result of the whole run: every different script error, by server, client and UI.

These come by themselves: new script errors, script that does not compile, a side without scripts and when it has them again, a level that loads or can be played, mods without the start function the game looks for, lines with your marks, and the end or crash of the game with its cause. Everything else stays in the log for `read`. `--all` tells every line.

## Jobs on this page

- [Get ready](#get-ready)
- [In which order to test](#in-which-order-to-test)
- [Start and stop a game](#start-and-stop-a-game)
- [Follow a game](#follow-a-game)
- [When script does not compile](#when-script-does-not-compile)
- [Errors you cause on purpose](#errors-you-cause-on-purpose)
- [Share a game folder](#share-a-game-folder)
- [Send a command and read the answer](#send-a-command-and-read-the-answer)
- [Use your own debug prints](#use-your-own-debug-prints)
- [Ask the plugins](#ask-the-plugins)
- [Say what you expect](#say-what-you-expect)
- [Read everything since the last answer](#read-everything-since-the-last-answer)
- [Change script without a new start](#change-script-without-a-new-start)
- [Ask what happened](#ask-what-happened)
- [Look at players and entities](#look-at-players-and-entities)
- [See what changed in the picture](#see-what-changed-in-the-picture)
- [When something fails](#when-something-fails)
- [When the game hangs](#when-the-game-hangs)
- [Watch a job of RUT](#watch-a-job-of-rut)
- [Save a session and play it again](#save-a-session-and-play-it-again)
- [Add your own fields and logs](#add-your-own-fields-and-logs)

Every command here starts with `resource_universal.exe runtime-diagnostics`. Add `--json` for an answer that a program reads. `--game-root` names the folder of the game and is not needed while only 1 game runs. A command that did not work, or during which a script error came, ends with exit code 1.

## Get ready

1. **Install the plugin.** Install "Live Console" in ReDeploy. Pictures also need "RSGD GPU Debugger".
2. **Know what it does.** It works only in a game started with `-dev` or `-devsdk`. It opens no network connection: RUT and the game exchange files in `platform\ReSourceLiveConsole` in the folder of the game.

## In which order to test

1. **Look it up.** Find out what the function or command should do and print.
2. **Print it.** Add debug prints with a mark of your own and the values as `name=value`, for example `[heat] value=40`.
3. **Run it.** Send the command or the code with `--tag` and `--expect`.
4. **Compare the text.** Output, errors, position, health, entities and console variables answer most questions.
5. **Take a picture last.** Use one only when the result is visual and cannot be predicted or read as text: HUD, effects, light, models, materials. Nobody needs a picture to know what `+forward` does.
6. **Look at 1 picture.** The answer says in words what changed and where. If you still need to look, open the small crop (`look.png`), not every picture.

## Start and stop a game

1. **Start.** `start --follow` stays until the game ends. Without `--follow` the command comes back when the level can be played, or says why it cannot. Its first line says that nobody follows, with the command that does.

   ```text
   start --follow --game-root "D:\Games\R5" --map mp_testingsandbox --mod MyMod
   ```

2. **See what runs.** `games` lists every running game with its map and whether RUT started it.
3. **Stop.** `stop` closes only a game that `start` has started, and puts back the video settings and the mod list.

"Test in game" in ReBuild, the live game of ReInterface and the unattended map tests start the game in the same way. They tell the same errors, and the settings of the game are put back afterwards too.

- **Other start options.** `--arguments` adds start options to those in the settings. `--only-arguments` uses yours in their place. Every test game also gets the options that let it go on after a script error.
- **In the background.** `--background` does not bring the window to the front. `--apart` runs the game unseen, with a copy of the settings, beside a game that is already open.

## Follow a game

`read --follow` follows a game that already runs. Only what comes from then on is told.

- **Marks.** `--tag` takes the mark of your debug prints and can be given several times. `notices --tag "[jump]"` adds one while the game runs, `notices --without "[jump]"` takes it away, and `notices` shows them.
- **Repeats.** The same script error is told at the 1st, 2nd, 4th, 8th time and so on, with the count. The end result has the total.
- **Floods.** When more than 20 lines of the same form come together (`--together`), the rest is held back and told as a count, 1 second later at first (`--gather`) and then ever less often.
- **Only errors.** `--errors` tells nothing else. `--until-error` ends at the first new script error. `--next-start` waits for the next start of the game.
- **How it ended.** Exit code 0: the time of `--timeout` is over, or a job is done. 3: a new script error with `--until-error`. 4: the game was closed. 5: the game crashed, or a job failed.

Every other command also gives the script errors since the last answer, whether or not somebody follows. They stand under "Not from this command". `run` ends at the first script error that nobody expected; `--go-on` lets it go on.

## Check scripts before the start

`start` first reads the scripts of every mod that is on and lists what the game would refuse, by mod and side: a `global` line after the first function, `#if` without `#endif`, `.s` in a file that is not `untyped`, a member that an enum does not have, and files that `scripts.rson` lists but that are missing. The start goes on either way. `--no-check` leaves it out.

- `check` does the same without a start. Errors that the scripts of the game have without any mod are only counted; `--all` names them.
- `check --compile FOLDER` compiles 1 mod with the compiler of the game, for every side. The game starts hidden for it and closes by itself.

## When script does not compile

A game that `start` begins goes on after a script error. `state` says so if it does not. Script that does not compile is different: that side then has no scripts at all.

1. **1 error at a time.** The game stops at the first error of each side, so the next one comes only after you have corrected this one.
2. **Correct the file.** A game that `start` has begun compiles again by itself until the file is right, then loads the level. No new start is needed. Until then it does not answer commands.
3. **Or it is closed.** The follower closes the game when a side had no scripts for 120 seconds (`--repair-time`). Plain `start` closes it at once. `--go-on` keeps it open.

In a game that was started another way, an error in server or client script ends the level for both. Correct the file, then send `disconnect` and `map NAME`. UI script is compiled again in every game.

## Errors you cause on purpose

`--expect-error "TEXT"` with `start`, `send`, `script`, `reload`, `run` or `notices` declares a script error that your test causes. The console of the game says "RUT test: the next error is deliberate" first, so somebody who watches knows. The error is marked as expected and does not count as a failure. `--expect` is something else: it compares a value.

## Share a game folder

`start` holds the folder for the length of the run, with your name from `--holder` and the process of the game. Somebody else gets "held by", or waits with `--wait-free SECONDS`. A hold whose process is gone counts as free. Use `hold` and `release` when you change files in the folder before the start and after the stop.

A game belongs to the one who holds it. `stop`, `send`, `script`, `reload`, `run`, `replay`, changes of settings and new marks need the same `--holder NAME` as the start. Without it they are refused and say who holds the game. `--anyway` uses it all the same. Reading is open to everybody: `games`, `read`, `state`, `entities` and `commands`.

For a game that another program has to start, such as a debugger, use `read --next-start --holder NAME`. It holds the folder and follows the game from its first line.

## Send a command and read the answer

1. **Send.** Give 1 or several commands, each in quotes.

   ```text
   send "sv_gravity 400" "sv_cheats"
   ```

2. **Read the answer.** Each command has its own output. An unknown command, one that needs `sv_cheats 1` and one that printed nothing are named as such. What the game printed right after it, warnings and script errors with their call stack follow.
3. **Listen longer.** `--listen 5` goes on for 5 seconds. `--until "Round started"` goes on until such a line or a script error comes, for 60 seconds unless `--listen` says another time.
4. **Read the times.** In the JSON, `times` has when the command was sent, when the game ran it, when its first line came and when it was done.
5. **Know the limit of the game.** 1 console command has at most 511 characters and 64 words. RUT sends the commands of a line with `;` one by one, so the limit counts for each. Longer work goes into `script`, which has no such limit.
6. **Find a name.** `commands gravity` searches all commands and console variables.
7. **Change a console variable for a while.** `convar --set sv_gravity=400` keeps the value from before, and `convar --restore` puts it back.

## Use your own debug prints

Give your mark with `--tag`. RUT waits until a line with it comes, or listens for the whole time with `--listen`, and gives only the lines with it and script errors. In the JSON, `tagged` has the values of each line as numbers, texts and vectors.

```text
script "MyMod_AddHeat( GetPlayerArray()[0], 40 )" --tag "[heat]"
```

## Ask the plugins

Every native plugin prints what it does, each line with its own name in front. Plugin Loader has to be installed.

```text
[ResourceMaterial] started build=8a979e1d file=ResourceMaterial.dll verbose=false
[ResourceMaterial] hook_not_set name=draw kind=patch at=r5apex.exe+0x10 problem="expected 48 8B, found 90 90"
[ResourceMaterial] state materials_ready=120
[ResourceMaterial] state_end count=14
```

1. **See what a plugin did.** `read --contains "[ResourceMaterial]"` gives all its lines since the start of the game: build, every hook and patch with its place, what it could not do and why, what it read. `start --follow --tag "[ResourceMaterial]"` tells them as they come.
2. **Ask for the state.** `send "plugin_state ResourceMaterial"` prints 1 value per line: hooks, counters, the last error and the plugin's own values. A part of the name is enough, and without a name every plugin answers. `state_end` is the last line of each.
3. **Ask for more detail.** `send "plugin_verbose ResourceMaterial 1"` turns detail lines on and `0` turns them off. To have them from the start, put the name of the plugin in `plugin_output.txt` beside its DLL.
4. **Know the form.** Text with spaces is in double quotes. Something wrong has `problem="what and why"`. An event that comes often is printed at 1, 10, 100 and so on, with `count`.

## Say what you expect

`--expect` takes a line, or a name with a value. The name is looked for in the printed values, then in the value the code returned, then in the console variables. The answer says met or not met, with the real value.

```text
script "MyMod_AddHeat( GetPlayerArray()[0], 40 )" --tag "[heat]" --expect value=40 --expect left=10..60 --expect "sv_gravity>=700"
```

## Read everything since the last answer

Every answer ends with a cursor. `read --since CURSOR` gives everything the game printed after it, also what no command caused. `read --reader NAME` remembers the place for you. `--errors` counts each different script error once. `--wait "text"` waits for a line, and `--follow` tells what comes.

## Change script without a new start

1. **Run new code.** `script` runs code on the server, or with `--side client` and `--side ui` on the others. `--file` reads it from a file. Code with `return` and a single expression give their value back.
2. **Read changed files.** `reload level` loads the level again with the changed server and client script. `reload ui` does it for UI script, and `reload weapons` for the weapon files.
3. **What does not work.** Code sent with `script` cannot define a named function or replace one of the game, because the game compiles it on its own. Change the file and use `reload level`. New RPAKs and plugins need a new start.

## Ask what happened

A game that RUT starts writes down what happens in it: entities that come and go, damage, deaths, weapons, script threads, signals and RPAKs. Look here before you guess at a cause. It also works after the game has crashed or while it hangs.

```text
now
events --seconds 20 --kind damage --entity "npc_*"
events --since 12:30:05 --to 12:30:07 --text SpawnWave
events --list
```

- `now` gives the state, the last events and the script that is busiest.
- `events` can be narrowed by time, kind, entity, mod and text. Script errors and the lines of plugins are in the same order of time.
- `--list` shows every kind with its values, how often it came and what recording it costs.
- `--record-not thread` stops a kind, and `--record thread.started --only "thread.function=Spawn*"` records only what fits.
- A follower adds the events that concern it to every script error, crash and hang.

More questions about the same facts:

```text
explain SpawnWave
diff 12:30:05 12:31:00
watch "GetPlayerArray()[0].GetHealth()" --name health
trace "Spawn*" --listen 5
```

- **Where it comes from.** `explain` takes a script function, weapon, sound, asset or entity name, or the number of an entity. It gives the files of the game and its mods that have it, its state, and what happened to it.
- **What changed.** `diff` compares 2 moments, or 1 moment with now: what came and is still there, what went, and how often everything happened. Values of `state` are compared when `state` or `now` read them at the first moment.
- **Tell me when it changes.** `watch` runs in the script of the game. Whoever follows the game gets every change. `--end health` stops it, and a new level stops all of them.
- **Who calls it.** `trace` records the calls of script functions with their arguments, without what they give back. `trace` without a name ends it.

The settings `liveEventsMegabytes` and `liveEventsTextBytes` say how much is kept. 0 MB records nothing.

## Look at players and entities

`state` gives the map, the game state and every player with position, view, health and weapon. `entities` lists entities by class, name or distance, with their key values:

```text
entities --class "prop_*" --near 1 --radius 500 --keys --first 10
```

`--near 1` is the entity with the index 1, or give 3 numbers for a position.

## See what changed in the picture

1. **Ask for it.** `send` and `script` take pictures only with `--pictures`. RUT takes 8 before (`--before` changes it, 3 is the least), runs the command, and takes as many as you say after it.

   ```text
   send "r_drawviewmodel 0" --pictures 1 --still
   ```

2. **Read the answer.** It says whether the picture changed, how much of it, and where. A game also moves by itself. RUT measures that with the pictures from before, and only what goes beyond it counts.
3. **Choose the moment.** `--delay` is the time until the first picture, 0.5 seconds if you leave it out. With `--until` or `--tag` the picture comes when that line comes.
4. **Keep the view still.** `--still` holds the players while the pictures are taken. `--slow 0.1` runs the game at a tenth of its speed. Both are put back afterwards.
5. **Look closer.** `--area X Y WIDTH HEIGHT` compares only this part at full size. `look.png` shows the largest changed area before and after, `sheet.png` the whole pictures with the changed parts marked.

### A picture at every step of a test

A test that writes a line at each step gets a picture at each one. Start this beside the game that `start --follow` runs:

```
step-pictures --game apex --game-root "FOLDER OF THE GAME" --log follow.txt --pattern "my step" --output pictures
```

`follow.txt` is the file the output of `start --follow` goes to. Each new line that matches gets a picture with the time and the step in its name; `steps.jsonl` lists them. A picture that fails is told, and the next step gets its own. `contact-sheet pictures` puts all of them on 1 page.

## When something fails

- **A part of the answer.** A field, log or picture that does not work is named under `notRead` or `pictures.failed` with the reason. The rest of the answer still comes.
- **The game ends or crashes.** The answer has the last lines, the last errors and the cause of the crash with its call stack. `start` begins a new game right away and first puts back the files the old one changed.

## When the game hangs

1. **The follower tells it by itself.** It says "THE GAME STANDS STILL" when the main thread or the server begins no new frame any more. With it come the last lines of the log, the calls each of these threads is in, and whether they wait or work without an end. Once frames come again, it says "THE GAME GOES ON".
2. **A slow load is no hang.** The limit is what Windows itself calls not responding, or the longest pause this game already had in the same state, whichever is more. While a level loads, it also has to do nothing at all: no busy thread, nothing read from disk, no new line. Otherwise you get "Still loading". `--hang-seconds` sets a limit of your own.
3. **See all threads at any time.** `stacks` shows where every thread of the running game is. `--thread` picks single ones, `--frames 8` shows only the innermost 8 calls. The follower writes the same list to `platform/ReSourceLiveConsole/stacks.txt`.
4. **Test the notice.** `hang 15` lets the main thread wait for 15 seconds, `--part server` the server, and `--works` lets it work without an end. An endless loop in script is no test, because the game ends it with a script error.

Addresses in the game count as in its program file, from `0x140000000`. Function names come from the tables under `functionTables` in `foundation/runtime_diagnostics/game-profiles.json`, and only where the program really has a function at that address. `stacks` reads only a game that RUT started.

## Watch a job of RUT

`read --job NAME` reads the live log of a job of RUT, such as a port or a map build, with the same cursors, filters and waiting. The name is a part of what `jobs` lists.

```text
read --job porting --since start --wait "texture"
```

`read --job NAME --follow` follows it like a game: each new step and each problem comes by itself, and the end with the result.

The answer also has the status of the job: step, progress, items at work, failures and the time left.

## Save a session and play it again

1. **Several steps at once.** `run` does commands, script, waiting and pictures in the order you give them.

   ```text
   run --set sv_gravity=400 --script "MyMod_Jump()" --wait "[jump] landed" --restore --save jump.json
   ```

2. **Save what you did.** `record` shows what was sent to this game and what came back, and `record --save test.json` keeps it.
3. **Play it again.** `replay test.json` runs the steps and says which of them gave something else. `--exact` also compares values and output.

**Measure what something has to do.** `scenario titan-call` calls a Titan and tells when it lands, stands up, thinks for itself and fires. When a step does not come, it shows the state of the Titan: animation, enemy, player, weapon and waiting scripts. `scenario` without a name lists all scenarios, `--with NAME=VALUE` sets their values, and `--learn FILE.json` keeps the times of a good run for comparison. Your mod can bring its own scenarios in its `live-test.json`.

## Add your own fields and logs

Put a file `live-test.json` in the folder of your mod. It works while the mod is on, and RUT does not have to change. The code is script code of your mod.

```json
{
  "format": "resource-live-test-data-v1",
  "state": {
    "players": { "fields": { "heat": "MyMod_GetHeat( player )" } },
    "turrets": {
      "side": "server",
      "each": "GetEntArrayByScriptName( \"my_turret\" )",
      "as": "turret",
      "fields": { "index": "turret.GetEntIndex()", "ammo": "MyMod_GetAmmo( turret )" }
    }
  },
  "logs": [ { "name": "my plugin", "path": "platform/MyPlugin*.log", "kind": "my plugin" } ],
  "kinds": [ { "kind": "heat", "pattern": "^\\[heat\\]" } ],
  "notices": [ { "pattern": "^\\[heat\\] overheated (\\w+)", "say": "{1} has overheated" } ]
}
```

- **state**: new fields in `players`, `level` and `entities`, or a new group. `side` is server, client or ui. `each` is the list and `as` the name of 1 of its entries in the code; without them the group is 1 set of values. A field that cannot be read is named with the reason, and the others still come.
- **logs**: more text files that are read together with the log of the game. `time` can be a pattern for the time in each line.
- **kinds**: a name for lines that fit a pattern, for `read --kind`.
- **notices**: lines that a follower tells by itself. `say` is the text, with `{1}` for the 1st group of the pattern. `kind` and `side` narrow it, and `"once": true` tells the same text only 1 time.

A mod or plugin can also add events. This one records every call of a function of the game:

```json
"events": { "sources": { "my.event": {
  "about": "Somebody opens a door",
  "side": "server",
  "pattern": "48 89 5C 24 08 57 48 83 EC ??",
  "fields": {
    "door": { "from": "rcx", "type": "entity" },
    "speed": { "from": "rcx", "path": "+0x10 * +0x24", "type": "float" }
  }
} } }
```

- **pattern**: the first bytes of the function, which have to be in the program exactly once. `??` stands for any byte.
- **from**: the register the function gets the value in, or `stack5` and up for the 5th argument and more.
- **path**: `+8` adds, `*` reads the pointer there, `@serverEntities` looks up an entity handle.
- **type**: a plain type such as `int32`, `float`, `text` and `vector`, or a described one such as `entity`, `weapon` and `damage`. `foundation/runtime_diagnostics/live-events.json` has them all.
- **when**: record it, or give the value, only when something has a value: `{ "from": "r8", "type": "int32", "atLeast": 1 }`.
- **namesFrom**: an enum of script, so a number is shown with its name.
- **repeat**: `"argument{n}": { "repeat": [1, 16], ... }` makes 1 value for each number, with `{n}` and `{n+1}` in its text.
- **trace**: the value that `trace` looks for, for example `"trace": "function"`. Use `"on": false` with it, so it records only when it is asked.
- **ends**: the event that this one ends, for example `{ "event": "entity.spawned", "by": "entity.index" }`. `diff` uses it.

`"places"` in the same file, beside `"events"`, says where `explain` looks: `files` is a file pattern and `line` a text pattern, both with `{name}`.

An event that does not fit the program is named with the reason, and the others still come. A plugin needs no entry: each line `[Name] event value=1` it prints is an event.
