# Units and formulas

[Back to the contents](README.md)

How the game measures things, and how to work out the number you need. Every formula has a worked example.

The formulas were read from the game's code. The examples are calculated, not measured in the game.

## Distance

The game measures in units. 1 unit is 1 inch.

- Metres to units: metres x 39.37. Example: 10 m x 39.37 = 393.7 units.
- Units to metres: units x 0.0254. Example: 1000 units x 0.0254 = 25.4 m.
- Units to feet: units / 12. Example: 72 units / 12 = 6 feet.

Useful sizes in Season 3:

| Thing | Units |
|---|---|
| Player standing | 80 high, eyes at 70 |
| Highest step a player walks up | 22 |
| Height of 1 stair step built by RUT | 18 |
| Highest coordinate in a map, each way from the centre | 65,536 |

## Directions and angles

An origin is written as X Y Z. Z is up.

Angles are written as pitch, yaw, roll, in degrees.

- Pitch: looking up or down. A positive pitch looks down.
- Yaw: turning left or right. 0 looks along +X, and 90 looks along +Y.
- Roll: tilting to the side.

The direction that angles look at:

```
x = cos(pitch) x cos(yaw)
y = cos(pitch) x sin(yaw)
z = -sin(pitch)
```

Example: pitch 30, yaw 90 gives x = 0, y = 0.866, z = -0.5. It looks along +Y and down.

In a script, `AnglesToForward( angles )` does this for you, and `VectorToAngles( direction )` goes the other way.

## Movement

These are the values of a normal Season 3 player. Speeds are in units per second (u/s).

| Value | Season 3 | TF\|2 multiplayer pilot |
|---|---|---|
| Walk speed | 173.5 | 173.5 |
| Sprint speed | 260 | 260 |
| Crouch speed | 80 | 80 |
| Gravity (`sv_gravity`) | 750 | 750 |
| Gravity scale of the player | 1.0 | 0.80 |
| Jump height | 56 | 60 |
| Step height | 22 | 18 |
| Slide slowdown | 100 | 50 |
| Standing height, eye height | 80, 70 | 72, 60 |
| Speed limit for anything that flies (`sv_maxvelocity`) | 34,000 | 12,100 |

The player values come from the settings files of a Season 3 installation with mods. They were not compared with an untouched one. A mod can change them.

The game does not remember a jump press made too early. The jump must be pressed when it can happen. A jump still works up to 0.2 s after the player leaves the ground.

Player movement is worked out on the player's computer and on the server. A movement value must be the same on both. If it is not, the player jerks back.

### Time to cover a distance

```
time = distance / speed
```

Example: a player sprints 1300 units at 260 u/s: 1300 / 260 = 5 s.

### Jump height and speed

```
upward speed = square root of (2 x sv_gravity x jump height)
time in the air = 2 x upward speed / (sv_gravity x gravity scale)
highest point = jump height / gravity scale
```

The gravity scale of the player does not change the upward speed. It changes how long the player stays in the air and how high the jump goes.

Example for Season 3: 2 x 750 x 56 = 84,000, and its square root is 289.8 u/s. Time in the air: 2 x 289.8 / 750 = 0.77 s. At sprint speed this covers 0.77 x 260 = 201 units on flat ground.

Example for a TF|2 pilot, with a jump height of 60 and a gravity scale of 0.80: the speed is the square root of (2 x 750 x 60) = 300 u/s. Time in the air: 2 x 300 / (750 x 0.80) = 1.0 s. Highest point: 60 / 0.80 = 75 units.

This is the plain physics. Air control and slopes change the distance a real player gets, so leave a margin and test the gap in the game.

### Slopes

A player can stand on a surface when the Z part of its direction is above 0.7. That is a slope of up to about 45.6 degrees. A steeper surface makes the player slide off.

```
slope in degrees = arctangent of (rise / run)
```

Example: a ramp that rises 128 over 256: arctangent of 0.5 = 26.6 degrees. A player can walk on it.

## Moving objects

### Brake distance

```
distance = speed x speed / (2 x acceleration)
```

Example: a train at 300 u/s with an acceleration of 100: 300 x 300 / (2 x 100) = 450 units. Give it at least that much track to stop.

### Speed and time of a mover

`NonPhysicsMoveTo` takes a time, not a speed.

```
time = distance / speed
```

Example: a lift that rises 480 units at 120 u/s needs 480 / 120 = 4 s.

The time to speed up plus the time to slow down must not be more than the whole time. If it is, the script stops with an error and the match ends. This is a real case that was seen in the game: a move of 0.093 s with 0.08 s at each end.

A safe rule: move for at least 0.2 s, and use the smaller of 0.08 s and a quarter of the time at each end.

Example: a move of 0.24 s. A quarter is 0.06 s, so use 0.06 at each end.

## Damage

### Damage over distance

A weapon has a near and a far damage, each with a distance.

- Closer than the near distance: the near damage.
- Between near and far, `damage_falloff_type` `linear`: the damage changes in a straight line.
- Past the far distance: the far damage, or on to the very far damage when that is set.

```
damage = near + (far - near) x (distance - near distance) / (far distance - near distance)
```

The result is cut to a whole number, not rounded.

Example: 30 near at 1000 units, 20 far at 2000 units. At 1350 units: 30 + (20 - 30) x 350 / 1000 = 26.5, so 26.

With `damage_falloff_type` `inverse` the damage drops fast at first and then slower:

```
k = damage_inverse_distance
damage = far + (near - far) x k / (distance - near distance + k)
```

Example: the same weapon with k = 500, at 1500 units: 20 + 10 x 500 / (500 + 500) = 25.

No weapon in the game's files that is in use has this type. 2 things to know about it:

- You must set `damage_inverse_distance`. It starts as -1, which divides by 0 just 1 unit past the near distance.
- The formula never reaches the far damage by itself. The damage drops in 1 step at the far distance.

### Headshots and other parts of the body

```
damage = damage at that distance x scale of the body part
```

`damage_headshot_scale` is 1.5 when a weapon does not set it. Example: 18 x 1.5 = 27.

### Shots to kill and time to kill

```
shots = health and shield / damage of 1 hit, rounded up
time = (shots - 1) / shots per second
```

Example: 200 health and shield, 18 damage, 13.5 shots per second. 200 / 18 = 11.1, so 12 shots. (12 - 1) / 13.5 = 0.81 s. The first shot costs no time.

### Damage per second

```
damage per second = damage of 1 hit x pellets per shot x shots per second
```

Example: 18 x 1 x 13.5 = 243.

### What happens when something is hit

1. The damage callbacks run. A script can change the damage here.
2. The damage is taken from the health. Players and NPCs keep the part behind the point: 10 hits of 0.5 take 5 health. For props and other plain entities the damage is cut to a whole number.
3. If less than 1 health is left, it becomes 0 and the target dies. A script can still prevent the death.
4. The killed callbacks run, and then the body or the entity is removed.

The highest health, and the most damage a script can do at once, is 524,287.

## Weapons

### Fire rate

`fire_rate` is shots per second.

```
time between shots = 1 / fire_rate
shots per minute = fire_rate x 60
```

Example: 13.5 shots per second is 0.074 s between shots and 810 per minute.

### Values changed by mods

When several mods change 1 value, the game sets first, then adds, then multiplies, then adds the late additions. Whole numbers are rounded at the end.

Example: `zoom_time_in` is 0.24 and a mod says `*0.75`: 0.24 x 0.75 = 0.18 s.

The syntax is in [Weapon mods](weapons.md#weapon-mods).

### Field of view

```
view without aiming = cl_fovScale x base view, rounded, and never above 115
view while aiming = zoom_fov x cl_fovScale
```

`cl_fovScale` goes from 1 to 1.7.

Example: the base view is 70 and the scale is 1.55205. Without aiming: 108.6, rounded to 109. With `zoom_fov` 60: 93.1.

These angles are for a 4:3 screen. For another screen shape:

```
real angle = 2 x arctangent of (width / height x 0.75 x tangent of (angle / 2))
```

Example: 90 on a 16:9 screen: 1.778 x 0.75 x tan(45) = 1.333, and 2 x arctangent of 1.333 = 106.3 degrees.

## Light

### Light colour and brightness

A light has the key `_light` or `_lightHDR` with 4 numbers: red, green, blue, brightness.

```
strength of a colour = linear(colour / 255) x brightness / 255
linear(c) = c / 12.92                            when c is 0.04045 or less
linear(c) = ((c + 0.055) / 1.055) ^ 2.4          when c is above 0.04045
```

Example: `255 128 0 400`. Red: 1 x 400 / 255 = 1.57. Green: 128 / 255 = 0.502, linear 0.216, x 1.57 = 0.339. Blue: 0.

So half of the red number gives about a fifth of the red light, not half. Doubling the brightness does double the light.

### How a light fades

A point or spot light ends at its radius R. You choose the distance H where it is at half strength.

```
f = H / R, kept between 0.3 and 0.7
k = (0.5 - f x f) / (f - f x f)
strength at distance d = 1 - k x (d / R) - (1 - k) x (d / R)^2
```

Example: H = 90, R = 300. f = 0.3, k = 0.41 / 0.21 = 1.952. At 150 units: 1 - 1.952 x 0.5 + 0.952 x 0.25 = 0.262. That is 26 % of the full strength.

- Without a half distance, f is 0.5. Then the light fades in a straight line.
- Without a radius, the game picks the distance where the light has fallen to 0.03. If there is none, it uses 2000 units.

With `_pbr_falloff` 1 the light fades like a real lamp:

```
window = 1 - ((d / R)^2)^2, never below 0
strength = 100,000 x window^2 / (d^2 + 1)
```

Example: R = 1000, d = 200. (0.2^2)^2 = 0.0016, window = 0.9984. 100,000 x 0.9968 / 40,001 = 2.49.

### Spot cones

`_inner_cone` and `_cone` are half angles. A cone of 20 lights 40 degrees in total.

```
radius of the light circle = distance x tangent of the cone
```

Example: a lamp 256 units above the floor with cone 30: 256 x 0.577 = 148 units.

## Sound

### Overlap of sound zones

When a player is near the edge of a sound zone, the zone fades with the distance to it.

```
weight = 1 - distance / fade distance
volume = square root of the weight
```

Where zones overlap, the zone with the highest `priority` is heard first. Zones with the same priority share, and what is left goes to the lower ones.

Example: the fade distance is 200 and the player is 100 units outside. The weight is 0.5, and the volume is 0.71.

### Who hears a sound

The server sends a sound of an entity to the players within 1.2 x its range, when the length and the range of the sound are known. A sound played at a point goes to everyone. Example: a sound with a range of 2000 units is sent to players up to 2400 units away.

## Numbers in scripts

### Whole numbers and flags

A flag setting holds several yes or no answers in 1 number. Each answer has its own value: 1, 2, 4, 8 and so on. Add up the ones you want.

Example: `USE_INPUT_LONG` is 2 and `USE_INPUT_ALT` is 4. Both together are 6. In a script: `USE_INPUT_LONG | USE_INPUT_ALT`.

To test 1 flag in a script:

```
if ( value & USE_INPUT_ALT )
	printt( "alternate use" )
```

The bit number n has the value 2^n. Example: spawn flag bit 7 is 2^7 = 128.

### Game time

`Time()` gives the game time in seconds, as a number with decimals. To wait until a moment, work out how long that is:

```
float endTime = Time() + 30.0
wait endTime - Time()
```

`host_timescale 0.3` runs the game at 30 % of its speed (seen in the game). 10 seconds of game time then take 10 / 0.3 = 33 seconds.
