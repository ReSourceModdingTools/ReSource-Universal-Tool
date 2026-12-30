# Limits

[Back to the contents](README.md)

How much fits. These limits come from the game, its scripts or its file formats, not from RUT.

Most facts on this page were read from the game's code and scripts, not measured while playing. Where something was watched in the game, it says "seen in the game".

"With plugin" is the limit when RUT's capacity plugin is installed.

## Maps

| What | Limit | Over the limit |
|---|---|---|
| Distance from the middle | 65,536 units | Things outside do not work |
| Static props | 500,000 | |
| Different models of static props | 65,536 | The game does not check it |
| Texture entries | 2048 | |
| Combinations of material and light page | 8192 | The game crashes (seen in the game). By the code the last few that still fit end at 8256. Stay at 8192 |
| Areas that hide each other | 1022 | ReBuild refuses more. See [What is not known yet](gaps.md#not-known) |
| Lights in the file | 16,352 | The game stops |
| Groups of trigger shapes | checked up to 64 groups with 128 planes | Not known above |
| 1 entity output, all fields together | 255 bytes | It is cut off |
| Length of a map name | 54 characters | |

Example for combinations: 200 materials that each lie on 10 light pages use 2000.

## Models

| What | Limit |
|---|---|
| Corners (vertices) per mesh | 65,536 |
| Bones | 256 |
| Detail levels (LODs) | 8 |
| Text of an animation event | 256 bytes |
| Models loaded by scripts | 4096, with the R5SDK 16,384 |

## Assets and textures

| What | Limit | With plugin |
|---|---|---|
| Assets known at the same time | 131,072 | 262,144 |
| Materials | 32,000 | 65,534 |
| Pictures for the interface (atlases) | 30 | 256 |
| Textures that load in steps | 16,384, with the R5SDK 32,768 | |
| Steps of a texture that load later | 7 | |
| STARPAK files per set | 4 | |

Too many atlases give no message. Memory is overwritten, and the game can crash later at another place.

## Weapons

| What | Limit |
|---|---|
| Weapon types in the game | 255 |
| Different names of weapon mods | 448, with plugin 32,767 |
| Mods in 1 weapon file | 31. More is an error |
| Changes by mods in 1 weapon file | 512 |
| Pellets per shot | 12. More stops the game |
| Recoil patterns | 32, with 64 bullets each |
| Blast patterns | 7 |
| Targets of a smart weapon | 8 |
| Time to reload | 10.23 seconds |
| Dropped weapons on the ground (`dropped_weapon_limit`) | 8. They disappear after 90 seconds (`sv_weapon_despawn_time`) |
| Looks of optics | 32 |

## NPCs

| What | Limit |
|---|---|
| Points in the AI graph | 8000 |
| AI hints | 2000. More stops the game |
| NPCs at the same time | 190 is the number the game plans for. Above it you get a warning, but the NPC is still made |
| Animation windows of scripts | 8 at work, 16 waiting |

## Scripts and network

| What | Limit |
|---|---|
| Script files | 1024 |
| Blocks inside blocks | 32 |
| Names of signals | 65,536 |
| Functions the server can call on a player's computer | 256, and the types of all their values together at most 2048 bytes. When either is full, the next function is not added |
| Values in 1 such call | 241 bytes |
| Text of 1 console command | 1024 characters |
| Console command that a script sends | 64 characters |
| Text of 1 `print` | 2048 characters |
| Chat text | 256 characters |
| Commands that scripts listen to on the client | 50 for all scripts, 15 pressed per frame |
| Kinds of damage flags | 32 |
| Realms | 0 to 63 |
| Teams | up to 126 |

Room for network variables, as the game's scripts set it. The game's own scripts already use part of it, and all mods share the rest.

| Place | Bool | Number | Big number | Time | Entity |
|---|---|---|---|---|---|
| `SNDC_GLOBAL` | 8 | 32 | 8 | 24 | 16 |
| `SNDC_PLAYER_GLOBAL` | 8 | 32 | 12 | 8 | 4 |
| `SNDC_PLAYER_EXCLUSIVE` | 16 | 32 | 8 | 8 | 8 |
| `SNDC_TITAN_SOUL` | 8 | 16 | 2 | 8 | 4 |
| `SNDC_DEATH_BOX` | 2 | 16 | 1 | 1 | 1 |

## Interface

| What | Limit |
|---|---|
| Widgets at the same time | 2704 |
| Surfaces for widgets | 256 |
| Pictures in 1 text | 64 |
| Styles inside styles in 1 text | 8 |
| Lines in 1 text | 64 |
| A screen on a model | 2 bones, 256 corners, 64 faces |

## Sound

| What | Limit |
|---|---|
| Sound banks from mods | 9 at work. The 10th is refused |
| Kinds of echo in a map | 128 |
| Sound meters | 4 |
| Length of a text in `trigger_soundscape`, such as `play_event` | 63 characters |

## Effects and colours

| What | Limit |
|---|---|
| Effects inside effects | 5 levels |
| Colour corrections at the same time | 3 |

## Mods and server

| What | Limit |
|---|---|
| Mods | 1024 |
| `sv_maxunlag` | 0 to 0.5 seconds |
| Status effect that the player's computer predicts: strength | above 0 up to 1 |
| Status effect that the player's computer predicts: time | above 0 up to 64 seconds |
| Reserved places on top of `max_players` | 5 |
