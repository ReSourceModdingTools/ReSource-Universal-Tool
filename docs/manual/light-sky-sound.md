# Light, sky, fog and sound

[Back to the contents](README.md)

How a map gets its light, its sky, its fog and its sounds. The sums are in [Units and formulas](units-and-formulas.md#light).

## Lights

| Entity | What it is |
|---|---|
| `light` | Shines in all directions |
| `light_spot` | Shines in a cone |
| `light_environment` | The sun and the light of the sky |

Light on walls is calculated when the map is baked. After you change a light, bake again.

### Keys of a light

| Key | What it does |
|---|---|
| `_light` | Colour and brightness: red, green, blue, brightness |
| `_lightHDR` | The same. When it is set, it is used instead of `_light` |
| `_zero_percent_distance` | Where the light ends |
| `_distance` | Where the light ends, used when the key above is empty |
| `_fifty_percent_distance` | Where half of the light is left |
| `_half_bright_fraction` | The same as a part of the whole distance |
| `_cone` | Outer angle of a spot, measured from the middle, above 0 and up to 90. When the map loads, the game cuts it to `light_maxcone`, which is 85 by default |
| `_inner_cone` | Angle inside which it is fully bright |
| `_exponent` | How soft the edge of a spot is. Above 1 is softer. 1 when not set |
| `pitch` | Up and down. Here a negative number looks down |

`pitch` is the other way round than in `angles`. See [Angles](units-and-formulas.md#directions-and-angles).

### The sun

| Key of `light_environment` | What it does |
|---|---|
| `angles`, `pitch` | Where the sun shines to |
| `_light` | Colour and brightness of the sun |
| `_ambient` | Colour and brightness of the sky light |
| `cloudmask`, `cloudoffset` | A texture for the shadows of clouds |

- Use 1 `light_environment`.
- `SunSpreadAngle` and `sun_highlight_size` are not read by the game. They were meant for the program that builds the map. An effect with RUT was not found.
- The sun and the sky light come only through surfaces with the material `tools/toolsskybox`.
- If the texture in `cloudmask` is missing, light and fog turn pink (seen in the game).
- A script on the player's computer can change the strength while playing: `GetLightEnvironmentEntity().ScaleSunSkyIntensity( 0.5, 0.8 )` gives half the sun and 80 percent of the sky.

## 3D sky

Far mountains and buildings are built small, in a separate closed room, and shown large.

1. Build the scenery at 1/1000 of its size.
2. Put a `sky_camera` in that room. Its place matches the middle of the map.
3. Give it the `targetname` `skybox_cam_level` and the `skyscale` 1000. The key `scale` sets the same number: leave it out.

Example: a mountain 500,000 units away and 80,000 units high becomes 500 units away and 80 units high.

## Fog

`env_fog_controller` holds the fog.

| Key | What it does |
|---|---|
| `fogenable` | 1 is on |
| `fogcolor`, `fogcolorstrength` | Colour, and how strong it is |
| `fogdensity` | How thick it gets, 0 to 1 |
| `fogdistoffset` | Distance at which it starts |
| `foghalfdisttop`, `foghalfdistbottom` | Distance at which it has half its thickness, high up and low down |
| `fogztop`, `fogzbottom` | What counts as high up and low down |
| `fogdircolor`, `fogdircolorstrength`, `fogdirhalfangle` | Other colour when you look towards the sun |
| `forceontosky` | 1 lets the fog cover the sky too |

Keys that start with `vl_` are for light beams in the fog. The colour `vl_color` goes from 0 to 1, not to 255.

These keys and classes from other games do nothing in Season 3: `disableWhenVfogEnabled`, `vfog_enabled`, `bounce_boost`, `lighting_mode`, `specular_bounce`, `strict_realtime` and the class `wind_volume`.

## Colours of the whole picture

`color_correction` changes all colours near it.

| Key | What it does |
|---|---|
| `filename` | The colour file |
| `minfalloff`, `maxfalloff` | Fully on inside the first distance, off beyond the second |
| `maxweight` | The strongest it gets, 0 to 1 |
| `fadeInDuration`, `fadeOutDuration` | Seconds |
| `exclusive` | Turns the others off |

- At most 3 can be active at the same time.
- The file must have the exact size: a `.raw_hdr` file 143,752 bytes, a `.raw` file 98,304 bytes. A `.raw_hdr` file of another size stops the game.

## Reflections

`env_cubemap` marks the place from which a reflection is taken. Put 1 in each room, at the height of the eyes, away from walls. Without any, shiny things look wrong.

## Light on things that move

Players, weapons and props get their light from light probes. RUT places them when it bakes the light. `info_lightprobe` adds one by hand.

## Sound in a map

| Entity | What it does |
|---|---|
| `ambient_generic` | A sound at a place |
| `trigger_soundscape` | A sound and an echo for a whole area |

### ambient_generic

| Key | What it does |
|---|---|
| `soundName` | Name of the sound event |
| `radius` | How far it is heard. 0 uses the range of the event itself |
| `enabled` | 1 plays from the start |

### trigger_soundscape

| Key | What it does |
|---|---|
| `soundscape_name` | A name for it |
| `play_event` | Sound event that plays inside |
| `environment` | The kind of echo |
| `priority` | Where areas overlap, the highest number wins. Areas with the same number share |
| `fade_dist` | Distance over which it fades |
| `occlusion_adjustment` | Changes how much walls take away |
| `floor_occlusion_base`, `floor_occlusion_incremental` | How much floors take away |

- It fades in over 2 seconds and out over 4 seconds.
- A map can have at most 128 kinds of echo. The first is called `default`.
- An area can have at most 32 floors.
- Every text here has at most 63 characters.
- Do not use `env_soundscape` from other Source games. Whether it does anything in Season 3 is [not known](gaps.md#not-known).
- The keys `floor_skip` and `allow_delegate_occlusion` are not read.

### Your own sounds

A sound event is in a sound bank. The bank must be listed in `scripts/audio/banks.rson` of the mod:

```
{ name: "my_sounds" }
```

At most 9 banks from mods work at the same time. The 10th is refused.

How to make one: [Sound](steps/sound.md).

If you hear nothing:

1. Is the name of the event exactly right? A wrong name gives no sound.
2. Is the bank in the list?
3. Are there more than 9 banks?
4. Is the player inside the radius?
