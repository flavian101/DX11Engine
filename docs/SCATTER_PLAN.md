# Scatter system: the plan

Status: all five phases are built (`scene/scatter/`, `ScatterInspector.cpp`, `ScatterHand.cpp`, `ScatterPresets.cpp`, `modes/ScatterMode.cpp`,
`modes/ScatterSelectTool.cpp`; tests in `scatter_*_tests`, `older_foliage_tests`, `scatter_ui_tests` and `selection_outline_tests`).

## What it is for

Put many things on any surface by rules, then edit any one of them by hand without losing the edit when the rules change.
One system that grows, in place of a new tool per kind of thing.

## Where we started from

Foliage (`scene/foliage/`) already gave us instanced drawing by tile, level of detail, shadows, rules, a brush and tools for single plants.
What stops it from being the scatter system:

| Today | Why it is in the way |
|---|---|
| It lives on a terrain; an instance is only x, z, turn, size, type | Nothing can stand on a rock, a wall or a roof, or be tilted by hand |
| Rules only decide while painting or filling | Changing a rule changes nothing until Fill or Reapply is used |
| An instance has no identity: it is found by its value | A hand edit cannot be told apart from what a rule placed |
| The rule is one fixed struct | Every new idea (noise, distance to water) means another field and another branch |

## The design

### A Scatter is an object in the scene

`ScatterComponent` on an entity of its own, so it can be named, hidden, duplicated and deleted like anything else. It holds:

- **Surfaces**: which objects it covers (terrains, rocks, models), and optionally an area.
- **Items**: what is placed. Each item has one or more variants with a weight: a model, a rock file, a built-in shape.
- **Rules**: a list per item (below).
- **Edits**: what was changed by hand.

The instances themselves are worked out, never saved. The scene stores the rules and the edits.

### Rules are small parts in a list

Each rule is a type of its own in a registry, as components are: its settings, how it saves, its few controls, and one question it
answers for a place ("how likely, 0 to 1?"). The answers are multiplied. Adding a rule is adding one file.

- First: spacing and density, slope, height, paint layer, keep out of water.
- Later: noise patches, distance to an object, near or away from another item, painted mask.
- How it stands is separate: size range, turn, lean to the surface, sink into it.

### Places keep their identity

The surface is divided into cells. Each cell has fixed candidate places, each with an id and its own fixed random numbers, made from the
seed, the surface, the item and the cell. A rule only decides which candidates stay. So lowering the density removes some and leaves the
others exactly where they were, and sculpting one hill changes nothing elsewhere.

On a terrain the cells are squares on the ground. On a model they are cubes in the model's own space, so the things on it move with it.

### Hand edits always survive

This is the part other tools leave open. The write-ups of Unreal 5.8's manual edits do not say what happens to an edit whose instance is gone
after a rule change, and Geo-Scatter turns most of its rules off when you convert to manual editing.

Here an edit is remembered by the instance's id **and** by its place:

- **Moved, turned, resized, another variant, added**: it is *pinned*. It stands where you put it, whatever the rules say, and rule-placed
  neighbours keep their distance from it.
- **Removed**: that candidate stays away. If the id no longer exists (the spacing or the seed changed), whatever lands nearest to the
  same spot, within half the spacing, is removed instead.
- **Reset** gives an instance, or all of them, back to the rules.

## Phases

Each one is usable by itself and is one commit, with tests.

1. **Core.** The component, the generator (terrain and model surfaces), the first rules, drawing, shadows, saving, undo, and an Inspector
   section. Generating runs on workers, tile by tile, and shows on the loading bar.
   *Done when:* a Scatter puts rocks on a terrain and on a big rock at once, a slider changes them live, and undo is as fast as now.
2. **Editing one item.** Click an instance to select it (its real shape, not a circle on the ground), outline it, and use the normal
   move / rotate / scale gizmo. Delete, reset, change variant, and *Make object*, which turns it into an ordinary object.
   *Done when:* an edited instance stays put through changes of every rule and of the seed.
3. **Scatter mode and the brush.** Paint and erase items on any surface; paint a mask that thins or thickens what the rules place.
   Noise and distance rules.
4. **Growing it.** Items that follow other items (mushrooms round trees), scatter presets as project files (`.dxscatter`), and an object of the
   scene as an item.
5. **Foliage moves in.** Foliage becomes a Scatter on a terrain: old scenes are converted when loaded, every plant where it was, and Foliage
   mode is replaced by Scatter mode. Until this phase foliage keeps working untouched.
   *As built:* the plants of an old scene are kept one by one as *planted* things (`ScatterPlanted`), which the rules neither place nor take
   away; what Foliage mode could do to many plants at once (select, move, reapply, replace) is in Scatter mode, for everything scattered.

## Risks, and how each is handled

- **Speed in a Debug build.** Only changed tiles are generated again. `edit_benchmark` gets a scatter case in phase 1, checked before phase 2.
- **Two systems for a while** (phases 1 to 4). They share one drawing path from the start, so there is no second renderer to keep in step.
- **Old scenes in phase 5.** The conversion is tested by comparing every plant's matrix before and after.
- **A model that changes shape** (a rock being sculpted). Its cells near the change are generated again; pinned items keep their place on it
  and are put back onto the new surface.

## Left out on purpose

- A node graph (Unreal PCG, Blender). A list of rules covers what is planned and is far simpler to use; the rule parts could feed a graph later.
- Placing on the GPU while the game runs (Horizon Zero Dawn). Worth it for worlds much larger than ours; hand editing needs the places on the CPU.
- Collision, wind, and fading at the draw distance. Useful, but separate from placing; each can be its own step.
- Scattering on animated models.

## Sources

- [Unreal: PCG overview](https://dev.epicgames.com/documentation/unreal-engine/procedural-content-generation-overview-for-unreal-engine): points with density, filtered, then spawned.
- [Unreal: Foliage mode](https://dev.epicgames.com/documentation/en-us/unreal-engine/foliage-mode-in-unreal-engine): painting on terrain and models alike.
- Manual edits in Unreal 5.8, from secondary sources: [PCG handbook](https://adventuresincausality.com/unreal/unreal-pcg/parameters-tools-overrides/), [StraySpark](https://www.strayspark.studio/blog/ue5-8-pcg-manual-artist-edits).
- [Blender: Distribute Points on Faces](https://docs.blender.org/manual/en/dev/modeling/geometry_nodes/point/distribute_points_on_faces.html): ids that stay the same when the density changes.
- [Geo-Scatter: manual mode](https://sites.google.com/view/scatter5docs/manual/manual-mode).
- [Guerrilla: GPU placement in Horizon Zero Dawn](https://www.guerrilla-games.com/read/gpu-based-procedural-placement-in-horizon-zero-dawn).
