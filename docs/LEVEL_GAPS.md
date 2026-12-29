# What the engine is missing for a level like The Forsaken Monastery

Written while building that scene (December 2026, engine at commit `0d5f455`). How such a level is made is in [LEVEL_GUIDE.md](LEVEL_GUIDE.md). Gaps
for stories and for fighting have their own list, [ENGINE_GAPS.md](ENGINE_GAPS.md); they are only named here where this level needs them.

*Importance* is for this kind of level: 5 = it cannot be built well by hand without it, 1 = nice to have. *Size*: small = days, medium = one or two weeks,
large = more (estimates). "How it was done" is the way round it in the scene. **Most of the scene was laid out by a script outside the engine, because the tools under
"Building" are missing.** Somebody working only in the editor would feel these gaps much more than the scene shows.

## The list

| Gap | Importance | Size |
|---|---|---|
| **Building** | | |
| Simple building shapes: boxes, ramps, stairs and walls with a size in metres (blockout) | 5 | medium |
| Pieces laid in a row, along a line or over an area | 5 | medium |
| Terraces, ramps and roads on the terrain by exact numbers | *done* | |
| A path that sets walls beside it (it shapes and paints the ground now) | 4 | with the rows |
| A plan picture shown on the ground to build after | 3 | small |
| **Rock and ground** | | |
| Rock on steep ground | *done* | |
| Models and ground that run into each other without an edge | 3 | medium |
| Finer ground only where it is needed (cliffs have it now) | 2 | large |
| Decals: moss, cracks, ivy, wet streaks | 3 | medium |
| Distant land as a thing of its own | 2 | medium |
| **Plants** | | |
| Keep-out areas and paths for a Scatter | *done, but for roofs and floors* | small |
| Climbing plants, and things that hang | 2 | medium |
| Wind | 3 | small |
| **Playing it** | | |
| Climbing ladders | 4 | medium |
| Doors, chests and levers that ask for a key | 4 | small |
| A fire to rest at, and coming back to it | 5 | small |
| Falling to one's death | 5 | small |
| Enemies, fighting, a boss, a wall of mist | 5 | large |
| Lifts | 1 | small |
| **Picture** | | |
| Shafts of light, fog in one place | 3 | medium |
| Clouds | 3 | done |
| Mist that lies in a valley | 2 | small |

## Building

### Simple building shapes (importance 5, medium)

- **What is there:** Create > Cube, Sphere and Plane, pulled to size by their scale. No ramp, no stairs, no cylinder, no wall with a hole for a door.
- **How it was done:** Not at all. The plan went straight to finished pieces, by script.
- **Others:** Unreal has geometry tools in the editor for this step, Unity has ProBuilder, Godot has CSG nodes (general knowledge, no page checked).
- **Proposal:** `BlockComponent` {shape: box, ramp, stairs, cylinder, arch, wall with openings; size in metres; number of steps}. The mesh is made from the numbers,
  as a Rock's is, with handles on its faces, a grid of one metre as its material, and a Collider if wanted. A group of blocks can later be exchanged for a prefab.
- **Why first:** walking a grey level is the step on which everything else depends, and today it is the one the engine helps with least.

### Pieces in a row, along a line, over an area (importance 5, medium)

- **What is there:** Snapping to a grid and to corners (hold V), Shift+D for a linked copy, prefabs.
- **How it was done:** The script's `run(from, to, pieces)` set every wall, floor and parapet. The scene has over a thousand of them.
- **Proposal:** `RowComponent` {pieces with weights, width of one piece, ends, corners, a seed}: drag from one point to another, and the row fills itself. The same for an area of
  floor. Children are ordinary linked copies, so a single one can still be changed.

### Terraces, ramps and roads by exact numbers (done)

- **What was missing:** Flatten works towards the height under the start of the stroke, with a round brush. The ground of the monastery was made by a script from outlines with
  heights and ways with heights at each point. When the level was made much higher, only those numbers changed; by hand it would have meant starting again.
- **What is there now:** A *Path* (Create > Path, Road or Terrace) with a *Ground shape* and a *Ground paint* on it. Each point has a height and a width in numbers. The ground follows when a point
  is moved, and is as it was where the path has left. A ring brings everything inside it to its height, with soft sides, a straight slope or ledges. How it works: [ROADMAP.md](ROADMAP.md), "Paths".
- **Still missing:** Stairs in the ground (a ramp is all it can do, and models are laid on it), a tunnel or a bridge (a terrain has one height for each spot), and one path that belongs to two shapes
  (each has its own).

### A path that sets walls beside it (importance 4, with the rows of pieces)

- **What is there:** The path shapes the ground, paints it, keeps plants off, and leads whatever follows it. Nothing sets pieces along it yet.
- **How it was done:** `beside(way, distance, pieces)` in the script.
- **Proposal:** The row of pieces (above) takes a path as its line.

### A plan picture on the ground (importance 3, small)

- **How it was done:** Places were read off the picture by eye and typed in.
- **Proposal:** An editor-only picture with a real size in metres, half transparent, laid over the terrain. A Plane with an image comes close today, but it goes into the hill.

## Rock and ground

### Rock on steep ground (done)

- **What was missing:** A cliff was the ground's own grid, pulled steep, or models leant against it. For this level a script chose about 400 places for rock faces, and wherever one met
  the ground there was a hard line.
- **What there is now:** A terrain can have *Cliffs* (Landscape mode, tab *Manage*, *Rock on steep ground*). Ground steeper than an angle becomes a rock face of its own: blocks, layers
  that end in ledges, cracks. It sinks into the ground at its edges, is drawn with the terrain's own layers, so there is no line where they meet, follows the ground as that is sculpted,
  and is solid wherever the terrain is. Five kinds of rock to start from. Plants stand on its ledges and not in its walls.
- **What it costs:** The crag of this level (512 m) becomes 2.4 million triangles up close and fewer from afar. They are made in the background in about 7 seconds when the scene is opened, and
  the game starts about 0.6 seconds later for making them solid. A wall that fills the picture takes about 5 ms more to draw on a small laptop card (Quadro P520, 1920 x 1080). *Detail*
  in its settings trades fineness for all of that.
- **What it is not:** The rock stands out from the ground by up to a few metres, and can lean over by that much. A cave or an arch is still a model.
- **What is left:** The 400 models of this level could go. Its rock faces were not touched.

### Models and ground run into each other (importance 3, medium)

- **What one sees:** A hard line where a wall or a model of a rock meets the ground. (The rock of *Cliffs* has none.)
- **Proposal:** A switch on a material: near the terrain, take the terrain's colour and normal, over a given distance. The terrain's height picture is on the GPU already.

### Finer ground only where it is needed (importance 2, large)

- **What is there:** At most 1025 x 1025 samples for one terrain, all equally far apart. 0.5 m between them makes 512 x 512 m.
- **What one sees:** On a cliff of 75 degrees one step of the grid is nearly 2 m of height, so the ground is coarse there. *Cliffs* put finer rock over it,
  which was the worst of it.
- **Today:** Several terrains side by side, a finer one in the middle. They can be joined.

### Decals (importance 3, medium)

See ENGINE_GAPS.md. This level wants them for moss on walls, streaks under windows, leaves on floors, and to hide that a kit repeats itself.

### Distant land (importance 2, medium)

- **How it was done:** Four coarse terrains round the first one, 8 m between samples, 2 km wide together. It works well, but the edges have to be fitted by a script.
- **Proposal:** "Make the land around" on a terrain: one button for the same thing, with mountains by numbers and the edge fitted on.

## Plants

### Keep-out areas for a Scatter (done, but for roofs and floors)

- **What was missing:** The rule *Distance to objects* measured only to the boxes of meshes, so paths and floors were kept free with hundreds of invisible empty entities ("Kept clear" in the Hierarchy).
- **What is there now:** The rule takes paths too. It measures to the edge of a road, and the inside of a ring counts as the path: keep away from it, or grow only there.
- **Still missing:** A switch "not where a roof or a floor is".

### Climbing plants and wind

Ivy over walls is in every picture of such a ruin. There is no tool for it; single planes with leaves are the way round it. For wind see ENGINE_GAPS.md.

## Playing it

### Climbing ladders (importance 4, medium)

- **What is there:** Nothing. The character walks, runs, jumps and steps up.
- **How it was done:** Stairs wherever your map has a ladder on the main path. The ladders in the scene are only to look at.
- **Proposal:** `LadderComponent` (foot, top, width) and a third way to move in the Character controller, with clips for climbing. The rider model has none.

### Doors, chests, levers (importance 4, small)

"Interact key" in ENGINE_GAPS.md. In the scene the iron gate opens by itself when somebody comes near *from the inside*, and the chests stay shut.

### Resting, dying, coming back (importance 5, small)

- **What is there:** Triggers and Scene doors. The bonfires burn, crackle and light, and do nothing.
- **What it means here:** The level now has 50 m of air beside its paths, and **a fall has no end**: the player lands in the valley and cannot come back up from most places. The only way
  back is to leave the game and start again.
- **Proposal:** "Respawn, kill areas, teleport" and "Save games and checkpoints" in ENGINE_GAPS.md. For this level they come before the fighting.

### Enemies, a boss, a wall of mist (importance 5, large)

"Fighting" in ENGINE_GAPS.md. The scene marks 20 or so places for them with empty entities under "Plan (fights and finds)", and a still figure stands in for the boss.

## Picture

### Shafts of light, fog in one place (importance 3, medium)

See ENGINE_GAPS.md. The height fog does most of the work here and does it well. What is missing is light that falls through the chapel's windows.

### Clouds (importance 3, done: Environment > Clouds)

- **What is there:** A clear sky by the time of day, or a sky picture.
- **What one sees:** The picture has a heavy sky. The scene's evening is clear.

### Mist that lies in a valley (importance 2, small)

- **How it was done:** Seven emitters with very large, very faint particles. Each has to be placed and sized by hand.

## Two faults found on the way, both fixed

* **A character climbed stairs at a fraction of its speed.** The round of its foot touches the edge of the next step nearly all the time, which the physics library takes for a slope too
  steep to stand on. That cost a third of the speed on the kit's stairs, and the Character controller took each of these moments for a wall and began to accelerate again. Now it
  lifts over a low edge, goes the whole way and sets down (`PhysicsWorld::MoveCharacter`). Measured: 98 to 101 % of full speed on steps from 0.15 to 0.35 m high, at 30, 60 and 240 pictures a
  second. In the level, three flights that took a minute take 12 seconds. The invisible boxes over the stairs ("Ramp over the steps") are not needed any more and can be deleted.
* **A river measured from the wrong ground where two terrains lie over each other.** It took the lowest, dug 22 m too deep and took an island in the lake with it. Now the ground is what one
  sees from above, everywhere: the highest that has no hole there (`TerrainQuery::HeightAt`, `TerrainWater`), and a river leaves a terrain alone that lies under another. So a large, coarse terrain for
  the mountains may lie under the whole level.

## What worked well

Terrain cliffs with rock laid on from three sides, the height fog, the river that dug its own bed and fell nearly 100 m, lamps by the dozen, the Scatter's rules, collision on
every piece of the kit, echoes in the halls, place names, and the gate as a shortcut (a Mover and a Trigger). None of these needed anything new.

## The order to build them in

What every game can use comes first; what belongs to this kind of game comes after.

**The engine**

1. **Simple building shapes.** Then you can make levels yourself, without a script and without a kit.
2. *Done:* **the path, and ground shaped by it**: terraces, roads, keep-out areas for plants, and things that follow it.
3. **Rows of pieces**, along a line or a path.
4. *Done:* **rock on steep ground**. Left of it: models that run into the ground without an edge.
5. **Decals, wind, light shafts.**

**The game's side** (still as components, but only wanted by some games)

6. **Respawn, falling to one's death, a fire to rest at.** Without them a level with cliffs cannot be played to its end.
7. **Interact key and ladders.**
8. **Fighting.**
