# Water simulation: the plan

Status: **phase 1, Ripples, and phase 4, Waves with a height, are built** (see *as built* under each); the others are not. Outside the phases the look of all water, the
surface of rivers and the waterfalls were made anew (`ROADMAP.md`, Water). What the water can do today is in `ROADMAP.md` (Water) and `LIGHTING.md` (Glass and water).

## What it is for

Water that answers. Someone who wades through a lake leaves rings, a crate floats and drifts down the river, a stone that falls in splashes,
and a sea has real waves that a boat rides on. A scene that asks for none of it looks as it does now and costs the same.

## Where we start from

| Today | What it means for this plan |
|---|---|
| The surface is flat. Its waves are a formula in `Water.ps.hlsl` that only tilts the light | Rings can be added to that tilt cheaply. Waves with a height need more: see phase 4 |
| A lake or a sea is made of large flat rectangles, a river of points 0.4 m apart | There are no points to lift, so waves with a height need a finer mesh near the camera |
| `WaterSheets` answers "how high is the water here?" for flat rectangles | Good enough for floating on lakes and seas. On a steep river it is too coarse, and it knows nothing of the current |
| A river mesh holds how fast it runs and where to (vertex data) | The current that carries things is there already, it only has to be asked for |
| Jolt can work out how much of a shape is under water and push it up (`Body::ApplyBuoyancyImpulse`) | Floating needs no physics of our own |
| The RHI cannot make compute shaders yet | A simulation on the graphics card would need that first |
| The player walks along the bed of a lake | Swimming is a feature of its own |

## What the others do

| Way | Who has it | What it gives | On a Quadro P520 (2 GB) |
|---|---|---|---|
| **Ripple height field**: a small grid, each cell pulled towards its neighbours | Godot's compute texture demo; many games | Rings round legs, rain, crates | **Pays off.** Cheap enough for the processor (measured below) |
| **Floating** by the water's height | Unreal: a Buoyancy component. Unity: scripts that ask for the height. Godot: add-ons | Crates, logs, boats | **Pays off.** No graphics cost |
| **A few summed waves** (Gerstner) | Unreal's Water: the only wave model it comes with | Swell on a sea or a big lake | **Pays off** where there is open water. The same formula runs in the shader and for floating, so both agree |
| **Foam, wakes, splashes** | Unity: foam generators, bow waves, decals | What makes the rest believable | **Pays off** in small doses: particles exist, foam can ride in the ripple grid |
| **FFT waves**: hundreds of waves at once | Unity HDRP: up to three bands. Godot: add-ons | The best looking open ocean | **Not now.** It needs compute shaders and a dense mesh, has to run a second time on the processor for floating, and does nothing for rivers, ponds and lakes |
| **Shallow water**: water that flows, piles up and runs round things | Unreal 5.6: Water Advanced for rivers, on Niagara Fluids. Epic says fluid simulations can be heavy and suggests baking them | A river that parts round a rock, a flood | **Not live.** Worked out once in the editor and stored as a flow map, it would pay off (phase 6) |
| **3D fluid** (FLIP) | Unreal: Niagara Fluids | Pouring, breaking waves | **No.** Epic itself calls it expensive |

Measured for this plan on the laptop's processor (i7-10810U, one thread, Release, a prototype of the plain formula):

| Grid | One step | Slopes for the shader | At 12.5 cm a cell |
|---|---|---|---|
| 128 x 128 | 0.03 ms | 0.03 ms | 16 m |
| 256 x 256 | 0.13 to 0.15 ms | 0.10 to 0.11 ms | 32 m |
| 512 x 512 | 1.1 to 1.3 ms | 0.4 to 0.5 ms | 64 m |

So the ripples run **on the processor**, 256 x 256 at most by default. The graphics card is what limits this laptop, not the processor; floating can
read the same heights without waiting for the card; and it is tested without a screen. The graphics cost is one
texture read for each pixel of water: 0.03 ms at 1920 x 1080.

## The design

- **Each feature is a component, added by hand.** None is added when water is made. They work with any River, Lake or Sea.
- **It runs only during Play**, like physics. Stop puts everything back, nothing that moves is saved, and undo has nothing new to go wrong on.
- **One question, one answer.** `WaterQuery` says for a place: how high is the surface, which way is up there, how fast does it run. Floating, splashes and
  swimming ask it, and each later phase only makes the answer better.
- **A scene without them** binds no texture, takes no other path in the shader and makes no world.

## Phases

Each is finished and tested before the next one starts. 1 and 2 can be done in either order. 3 needs 1. 4 helps most after 2.

### 1. Ripples

`WaterRipplesComponent`, on a body of water: strength, how fast rings die down, how fine (8, 12.5 or 25 cm), rain (drops a second).

- A window of water follows the player (or the camera). It moves by whole cells, so nothing swims, and fades out at its border.
- Characters and Rigid bodies that touch the surface push it down and let it go: rings when they step in or out, jump or fall in, a V behind them when they move. What stands still makes none.
- Something else that should do so (a boat on a Mover) gets a small `WaterDisturberComponent`: a radius and a strength.
- Rings bounce off the shore and off banks, because cells without water are walls.
- The shader adds the grid's slope to its own ripples, so rings bend the bed and catch the sun without anything new.

*Limits:* the surface stays flat, so rings are seen by their light and not at the outline. One window at a time. On a river the rings do not drift with the current yet.

*Done when:* walking through a lake leaves rings and a wake, it is added and removed with undo and saved, a scene without it gives the same picture bit for bit,
and one with it takes at most 0.3 ms more on the processor and 0.3 ms on the graphics card at 1920 x 1080.

#### Phase 1 as built

Add component > *Water ripples* on a River, Lake or Sea; it shows in Play. *Water disturber* is for what is neither a character nor a Rigid body.

| File | What it does |
|---|---|
| `scene/water/RippleField` | The simulation: 256 x 256 cells, steps of 1/60 s, numbers only. Works only where something moves, and rests when nothing does |
| `scene/water/WaterQuery` | How high the surface is at a place, from the water's own mesh (a river's slope as well). Phases 2 and 4 build on it |
| `scene/water/WaterRipplesComponent.h` | The two components and what belongs to a running game |
| `game/WaterRipples` | Who does what to the water: characters, Rigid bodies by their shape's outline, disturbers, rain |
| `renderer/Systems/RippleGpu` | The slopes as a texture, only the rows that changed |
| `Water.ps.hlsl` (`WATER_RIPPLES`) | Adds them to the waves. A shader variant of its own: water without the component takes the old path |

- Something that falls in makes a dimple once, the deeper the faster it falls.
- Rings fade as a whole. (Slowing the water down instead left a bulge that crept away for many seconds.)
- Measured on the laptop, somebody running through a lake: 0.08 ms for the game's part and 0.12 ms for the texture on the processor, 0.03 ms on the
  graphics card. In the frame in which the window moves on 0.24 ms, in the first frame of the game about 8 ms once. Without the component: nothing.
- At 25 frames a second the rings are up to 10 % off those at 60: what moves is only known once a frame.
- Moving the water itself while the game runs reads its mesh again in every frame; for a large one that is slow.
- Tests: `ripple_field_tests`, `water_ripples_tests`, `water_ripples_render_tests` (all with `--cost`, the last with `--look`), `inspector_ui_tests`.

### 2. Floating

`FloatsComponent`, on a Rigid body: how well it floats (cork, wood, barely, sinks, or a number), how much the water slows it, whether the current carries it.

- `WaterQuery` with the real height of a river's surface and its current. Jolt works out the share under water for the body's own shape, so a log lies flat
  and a crate tilts, in the fixed steps of 1/60 s that physics already takes.
- Long things ask in several places, so a boat pitches on phase 4's waves.

*Done when:* a crate settles at the same depth at 30 and 144 frames a second and comes to rest, a log goes down the river to the lake, and 200 floating crates take under 0.5 ms.

### 3. Splashes and foam

- `WaterSplashComponent`, on a body of water: a particle burst where something falls in, larger the harder it hits, and drops where something wades.
- Foam that lies on the water behind what moves and fades: one more value in the ripple grid, carried by the current. The rings drift with it too.

*Done when:* a falling crate splashes once and not every frame, and a wake leaves foam that goes away.

### 4. Waves with a height

`WaterWavesComponent`, on a Sea or a Lake: wind direction and strength, height, length, choppiness; calm near the shore by the water's depth.

- Up to eight summed waves, the same formula in the shader and in `WaterQuery`.
- A finer mesh near the camera, only for water that has this component.

*Done when:* a crate rides on the wave one sees (within 2 cm), the horizon has no gaps between coarse and fine water, and it takes at most 1 ms on the graphics card.

#### Phase 4 as built

Add component > *Water waves* on a Lake or a Sea: a preset (Lake breeze to Storm) or Height, Length, Direction, Spread and Choppiness. Waves move in the
editor too, as the ripples of the water do.

| Part | What it does |
|---|---|
| `scene/water/WaveSet` | The eight trains as numbers: where the waves carry a point, how high they stand over a place. Waves too steep to stand are made lower (a seventh of their length at most), and none turns over into a loop |
| `scene/water/WaterBed` | How deep the water is and where it is, from the terrain: waves get calm in the shallows and end at the shore |
| `scene/water/WaveGrid` | Which squares of the grid are drawn: small near the eye, twice as large with each doubling of the distance, sliding into each other without gaps |
| `scene/water/WaterWaves` | Brings them up to date in a scene, one clock for all. `LiftAt(water, x, z, ahead)` is how high the surface stands over still water, now or in a moment: what phase 2 asks |
| `renderer/Systems/WavesGpu`, `RippleImage` | The bed as a texture, the numbers of a draw, and one square of small ripples that the shader lays over the waves in three sizes |
| `WaterWaves.vs.hlsl`, `waterwaves.hlsli`, `Water.ps.hlsl` (`WATER_WAVES`) | The same formula on the graphics card. A shader variant of its own: water without the component is drawn from the same instructions as before |

- What is drawn is within 0.3 to 1.6 cm of `LiftAt` near the eye; checked in the picture too, with plates 2 cm over and 2 cm under the water. Further away the grid
  is coarser: up to 3 cm off at 25 m, 13 cm at 60 m for the small waves of a lake.
- Rings (phase 1) take the raised water as their level, so somebody at the surface dents it where it is.
- The four long trains are worked out at the grid's points and the four short ones for every pixel; past the distance where the grid is too coarse, all eight are.
- Measured on the laptop (Quadro P520, 1920 x 1080), more than the same water without the component: 0.7 ms for a rough sea or a storm, 0.3 ms from
  45 m up, under 0.2 ms for a lake, a shore and a calm sea (the ripples are cheaper than those of flat water, which pays for much of the grid). On the
  processor 0.02 ms to choose the squares, and under 1 us to ask for a height.
- Tests: `water_waves_tests` (`--cost`), `water_waves_render_tests` (`--plates`, `--gaps`, `--look`, `--cost`), `inspector_ui_tests`.

### 5. In the water

- Swimming, as a choice of the Character controller: it floats at the surface, dives and climbs out.
- The look from under the water: the water's own colour as fog, and a line where the camera breaks the surface.

### 6. Later, when a game needs it

- A river's current worked out round rocks and stored as a flow map (shallow water, once, in the editor).
- Compute shaders in the RHI, and with them FFT waves for a game that is mostly open sea.

## My advice

(Before phase 1; next is **2, Floating**.) Start with **1, Ripples**: it is what one sees at once with any character and any water, and phases 3 and 4 build on its texture and its shader path. Start with
**2, Floating**, if things to play with matter more than the look: it is less work, because Jolt does the hard part.

## Sources

- Unreal: [Water system](https://dev.epicgames.com/documentation/en-us/unreal-engine/water-system-in-unreal-engine),
  [Buoyancy component](https://dev.epicgames.com/documentation/unreal-engine/water-buoyancy-component-in-unreal-engine?lang=en-US),
  [Water waves](https://dev.epicgames.com/documentation/en-us/unreal-engine/simulating-waves-using-the-water-waves-asset-in-unreal-engine),
  [Fluid simulation overview](https://dev.epicgames.com/documentation/en-us/unreal-engine/fluid-simulation-in-unreal-engine---overview)
- Unity HDRP: [Simulation](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/water-water-system-simulation.html),
  [Quality and performance](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/water-quality-and-performance-decisions.html),
  [Deformers](https://docs.unity3d.com/Packages/com.unity.render-pipelines.high-definition@17.0/manual/water-deform-a-water-surface.html)
- Godot: [Compute texture demo](https://godotengine.org/asset-library/asset/2764), [GodotOceanWaves](https://github.com/2Retr0/GodotOceanWaves)
