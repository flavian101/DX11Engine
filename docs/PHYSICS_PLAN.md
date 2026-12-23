# Collision and physics: the plan

Status: phases 1 to 4 are built (see [Phase 1](#phase-1-as-built), [Phase 2](#phase-2-as-built), [Phase 3](#phase-3-as-built) and
[Phase 4 as built](#phase-4-as-built)). Phase 5 is still a plan.

## What it is for

The player stops at trees, rocks and walls, climbs a staircase built from stones, and stands on models. Areas notice who walks into them.
Things fall, stack and can be pushed. We use a library for the physics itself (**Jolt Physics**, MIT, version 5.7.0) and build everything
around it: our components, the shapes, and the editor.

## Where we started from

| Today | Why it is in the way |
|---|---|
| `GameSystems::StepCharacter` asks the terrain for its height, and nothing else | The player walks through every object and falls through a bridge |
| `StepSpringArm` tests the terrain only | A third-person camera goes through walls |
| `MeshBvh` finds the triangle a ray hits | Right for clicking and snapping, but it answers rays only: no player, no stacking |
| A scattered thing is not an entity | Thousands of trees need collision without thousands of components |

## The design

### A scene asks for physics

This is an engine for any game, and many scenes need no physics. So nothing gets it by itself: placing an object adds no Collider, and Play makes
no physics world until the scene has something that uses one (a Collider, a character, or a spring arm that stops at things). A scene without
any pays nothing.

### Jolt stays behind one door

`DXEngine/src/physics/` holds a `PhysicsWorld` class with an interface of our own: make a body, move it, step, cast a ray or a shape,
move a character. Only its `.cpp` files include Jolt. Components, scene files and the editor never name it, so it could be replaced.

### Three components, each on its own

- **Collider**: the entity is solid. A shape: *Automatic*, box, sphere, capsule, hull (a tight wrapping) or the exact triangles, with an offset
  and a size; plus friction and bounce.
- **Rigid body**: the entity falls and is pushed. Mass, damping, gravity on or off, and which axes are locked. Needs a Collider.
- **Trigger**: an area that is not solid and notices what enters and leaves. Uses the same shapes.

A Collider without a Rigid body never moves by itself. If a Mover, a Rotator or a parent moves it, it carries and pushes others (a lift, a door).

A terrain has a **Solid** switch instead of a component. It is on, because ground is nearly always for standing on, and it costs nothing in a scene
where nobody does. The player's capsule (height, width, step height, steepest slope) is part of the
Character controller, because a character is moved by its own rules and not by forces.

### Colliders for many things at once

**Tools > Colliders** adds them to the selection or the whole scene, or takes them away, in one undo step. **Add when placing** (off at first, the
editor remembers it) gives every model, rock and basic shape one as it is placed.

*Automatic* means: a rock gets a hull, a box or sphere gets itself, a model that never moves gets its exact triangles (taken from a coarser level
of detail when it is heavy), and one with a Rigid body gets a hull, because Jolt's triangle shapes are meant for things that stay put.

### Physics exists only while the game runs

The world is made at Play and dropped at Stop, like the rest of the game (`GameRuntime`). `SceneSnapshot` already puts the scene back. So sculpting
never has to update physics, which removes a whole class of bugs.

What must not happen is a slow Play. Shapes are therefore kept between plays, one per mesh and size, and made on the job system with the loading
bar. The player is held still until the ground under them is ready.

### The order of a frame

1. Mover and Rotator say where doors and lifts go.
2. **Physics** steps 60 times a second whatever the frame rate, and writes where things are, blended between two steps so movement is smooth.
3. The character moves, once per frame, so looking and walking feel immediate.
4. The spring arm places the camera, now stopped by anything solid.
5. Animation and transforms follow, as today.

Jolt reports contacts from several threads at once. We collect them and hand them out on the main thread after the step.

### Terrain: its triangles and its holes

Jolt has a shape for terrain: a grid of heights. We make one body per 64 x 64 squares, the size of our own height tiles, so a tile that did not
change keeps its shape.

Both cut every square of ground into two triangles, but along **opposite diagonals** (ours in `MeshResource.cpp`, Jolt's in `HeightFieldShape.cpp`).
Given our heights as they are, Jolt's ground would lie slightly above or below the one you see wherever it is uneven. Handing it the grid turned by a
quarter, and turning the body back, makes the two the same.

Holes need care too. We cut whole **squares**; Jolt leaves out **points**, and every triangle touching such a point goes with it. A hole would come
out one square too wide on every side, and the player would fall through solid ground beside a cave. So a tile with a hole in it uses exact
triangles instead, and all others use the fast grid.

### Scattered things

A tree needs a capsule round its trunk, not its leaves. Each Scatter item gets a **Collision** setting: none, trunk (a capsule with a width and
height), hull, or exact. Like everything else it is none until asked for. With **Add when placing** on, new items start sensibly: trees a trunk,
rocks a hull, bushes and grass none.

Bodies are made per 32 m scatter tile, only near the player and near moving bodies, in one batch, and removed again with some slack so that walking
along a border does not make and drop them over and over. All trees of a kind share one shape.

### In the editor

- **View > Collision** draws the shapes as lines over the scene: green for solid, blue for moving, yellow for triggers. It works while editing and
  while playing, which is how you find out why something is stuck.
- The Inspector edits each component; the size of a box, sphere or capsule can be dragged in the viewport.
- A selected Collider always shows its shape.

## Phases

Each is finished, tested and committed before the next one starts.

1. **The player meets the world.** Jolt in the build, `PhysicsWorld`, terrain with holes, the Collider component with its basic shapes, hulls and exact
   triangles, the character on Jolt, and the spring arm. The Collider's Inspector.
   *Done when:* the player climbs a staircase of stones, is stopped by a wall, slides along it, and walks into a cave through a terrain hole.
   **Done.**
2. **Shapes you can see.** View > Collision, dragging sizes, Tools > Colliders, shapes made on workers and kept. Physics only where a scene asks
   for it.
   *Done when:* Play is no more than 0.1 s slower the second time in a scene with a heavy model.
   **Done.**
3. **Scatter collision.** The item setting, bodies near the player. `samples/Forest` gets solid trees.
   *Done when:* the player cannot walk through a pine, and frame time in the forest rises by less than 0.5 ms in Release.
   **Done.**
4. **Triggers.** The component, "entered" and "left" for game systems, and a first use: a door (Mover) that opens when someone comes near.
   *Done when:* switching scenes can be built on it, which is the next feature after this plan.
   **Done.**
5. **Falling and pushing.** Rigid body, the player pushes things, lifts carry them, and **Drop to rest** in the editor: let the selected things
   fall, then keep where they end up, as one undo step. Useful for a pile of stones.
   *Done when:* a stack of ten boxes stands still for a minute, and a stone pile settles without shaking.

## Phase 1 as built

| File | What it does |
|---|---|
| `physics/PhysicsShape` | Makes shapes: box, sphere, capsule, hull, triangles, ground |
| `physics/PhysicsWorld` | The world: bodies, rays, swept balls, characters. With `PhysicsShape.cpp` the only place that knows Jolt |
| `physics/ColliderComponent.h` | The component |
| `physics/ColliderShapes` | From a Collider or a piece of terrain to a shape; "Fit to the model" |
| `physics/ScenePhysics` | Keeps a world in step with a scene: what was made, removed, changed or moved |

What differs from the plan, or was not in it:

- **Nothing steps 60 times a second yet**, because nothing falls yet. That comes with the Rigid body (phase 5).
- **A Collider on a model covers its pieces**, except pieces with a Collider of their own. Equal things (a hundred copies of a rock) share one shape.
- **Moved things are put in their new place at once**, and who stands on them is moved by exactly as much. Jolt's own way (leave it where it was, with a
  speed) let the player sink into a lift in long frames.
- **One step of the game is 0.1 s at most** (`GameRuntime::kLongestStep`). After a hitch the game goes on where it was instead of leaping.
- **After a step up, the view glides** instead of jumping by the height of the step.
- **The spring arm sweeps a ball** as large as its margin, so the camera also keeps its distance from what it passes.

Measured in Release: a 1025 x 1025 terrain and 500 rocks take about 30 ms at Play and 0.05 ms a frame while nothing moves; one move of the player takes
0.005 ms (0.007 ms in Debug, where Jolt is built optimised as well). The ground is at most 0.0008 m from the drawn triangles. So AVX stays off.

## Phase 2 as built

| File | What it does |
|---|---|
| `physics/ShapeCache` | Keeps the shapes made of meshes, and their lines, between plays. Makes them on workers |
| `renderer/Passes/LinesPass` | Lines in the world over a view's picture, for anything that wants them (`RenderView::SetLines`) |
| `editor/CollisionView` | From what is solid in a scene to those lines |
| `editor/ColliderHandles` | "Edit shape": dots on a box, sphere or capsule to drag |
| `editor/ColliderTools` | Tools > Colliders, and "Add when placing" |

- **The lines are the shape things really bump into**, taken from Jolt and not from the drawn model. Green stands still, blue moves. Behind
  something they are faint. Edges that only divide a flat face are left out; of a very fine shape only the sharper edges are drawn.
- **View > Collision stays on during Play** when it was on before. A selected Collider shows its shape whether it is on or not.
- **A terrain is not drawn**: it is solid exactly as it looks.
- **One Collider per object, not per piece.** A model is known by its meshes coming from one file. An empty that holds several objects is looked into,
  and a piece that a Mover or a Rotator turns gets its own. Animated models get a capsule round them, because their triangles stay as they were
  modelled while the picture moves.
- **A shape is forgotten** when its mesh is gone or was changed.

Measured in Release: Play with a model of 405 600 triangles in 24 pieces takes 377 ms the first time and 0.4 ms the second. Showing 1000 Colliders
costs 0.9 ms a frame on the processor; not showing them costs nothing.

## Phase 3 as built

| File | What it does |
|---|---|
| `ScatterItem::solid`, `trunkWidth`, `trunkHeight` | The setting, saved with the Scatter only when it is used |
| `physics/ScatterSolids` | What a scattered thing is: its trunk (measured from the model), its hull, its triangles |
| `physics/ScatterPhysics` | Bodies for the things near somebody, by the Scatter's tiles |

- **A trunk is measured from the model**, close above the ground, so leaves and branches do not count. A width and a height of one's own can be given
  in the Inspector (Collision section).
- **Near** means within 40 m of a character, or of a spring arm that stops at things. They go again past 56 m. The nearest come first; about
  1000 things at most come in one frame, whole tiles at a time.
- **All of a kind share one hull or one set of triangles**, whatever their sizes. A trunk is a capsule, which costs nothing to make.
- **It follows what changes while the game runs**: the setting, the rules, a surface that moves (its things carry who stands on them).
- **Solid scattered things alone do not start physics.** Somebody has to be there who could walk into them.
- **View > Collision** shows those within 60 m of the camera, 2000 at most.
- What a ray hits is told as the Scatter, not as the single thing.

Measured in Release: in `samples/Forest` a frame of physics takes 0.008 ms, 0.003 ms more than with trees that are not solid. Walking through 24 000 trees with
about 390 of them solid at a time takes 0.007 ms a frame on average and 0.5 ms at most.

## Phase 4 as built

| File | What it does |
|---|---|
| `physics/TriggerComponent.h` | A box, sphere or capsule, and who is `inside`, who `entered` and who `left` in this frame |
| `game/Triggers` | Finds that out once a frame, after the characters have moved |
| `MoverComponent::trigger`, `stay` | The Trigger a Mover waits for, and how long it stays at the end after the last one left |

- **A game reads it in its own system**: `for (entt::entity who : trigger.runtime.entered)`. Systems added after the built-in ones see somebody enter in
  the same frame, and each entering and leaving is seen in exactly one.
- **It notices characters.** Things that fall and roll come with the Rigid body (phase 5). A character does not set off a Trigger that hangs on itself.
- **Quick ones are not missed**: the way since the last frame is looked at too. More than 5 m in one frame counts as put elsewhere, not walked.
- **Somebody who is removed from the scene has left.** Somebody who starts inside has entered.
- **It starts no physics.** A character's capsule is held against the shapes near it, without a physics world.
- **A door is a Mover that waits.** *Goes back* on: it shuts again when nobody is there. Off: it opens once. If somebody comes while it is shutting,
  it turns round where it is. Several Movers can wait for one Trigger (two halves of a gate).
- **In the Inspector** a Mover has *Waits for* (a list, or a Trigger dropped from the Hierarchy) and *Move when somebody comes near*, which puts a
  Trigger round the object, beside it and not under it: it must not move along with the door.
- **Copies.** Duplicate a door together with its Trigger and the copy waits for the copied one. Linked copies each keep their own.
- **View > Collision** draws a Trigger yellow, and orange while somebody is in it. A selected Mover shows the one it waits for.

Measured in Release: 1000 Triggers and one character take 0.10 ms a frame.

## Building Jolt

It becomes a git submodule fixed at `v5.7.0`, built in `cmake/ThirdParty.cmake` like the others. Its defaults do not fit ours, so these are set:

| Jolt option | We set | Why |
|---|---|---|
| `USE_STATIC_MSVC_RUNTIME_LIBRARY` | off | We use the DLL runtime; mixing the two does not link |
| `OVERRIDE_CXX_FLAGS`, `INTERPROCEDURAL_OPTIMIZATION` | off | Our flags stay ours, and linking stays quick |
| `CPP_RTTI_ENABLED` | on | We derive from its classes in code built with RTTI |
| `FLOATING_POINT_EXCEPTIONS_ENABLED` | off | It would stop the program on harmless maths in the rest of the engine |
| `USE_AVX`, `USE_AVX2` and what goes with them | off | The game also starts on older processors. Measured in phase 1; on again if it matters |
| `JPH_USE_DX12`, `JPH_USE_VK`, `JPH_USE_CPU_COMPUTE` | off | Only its hair simulation uses them |
| `ENABLE_ALL_WARNINGS`, `ENABLE_INSTALL` | off | Its warnings are not ours to fix |

As with meshoptimizer, it is built optimised in Debug too. Its asserts stay on in Debug.
Build Game puts Jolt's license text beside the game.

## Risks, and how each is handled

- **The player feels different.** Walk, run, jump and gravity keep their settings and values. The present character tests must pass on flat and
  sloped terrain before the old code goes.
- **Catching on seams** between two tiles or two floor pieces. Jolt handles edges inside one shape, not between bodies. A test rolls a ball and
  walks the player over every tile border; Jolt's extra edge check is turned on for things that move.
- **The ground you see is not the ground you stand on.** A test compares the drawn triangles with Jolt's at thousands of
  points, on rough ground (see the diagonals above). A distant tile is drawn coarser, but the player always stands on the finest.
- **Odd sizes.** Jolt cannot shear a shape and some shapes only scale evenly. The size is worked into the shape when it is made, and the Inspector
  says when a shape had to be adjusted.
- **Very small or large things.** Jolt is tuned for moving things of 0.1 to 10 m. A Rigid body outside that gets a note in the Inspector.
- **Fast things passing through thin walls.** A "fast" tick on the Rigid body uses Jolt's swept test.
- **A moving body with a parent.** It moves on its own while playing; its local position is worked back from the parent, as the gizmo does.
- **Speed.** `edit_benchmark` gets a play case: the forest, a 1025 x 1025 terrain and 500 bodies. Numbers go into the roadmap with each phase.

## Tests

`physics_world_tests` (no window or graphics card): falling, resting, rays, shapes at odd sizes, terrain against our own heights, holes exactly one
square wide. `trigger_tests`: entering and leaving, quick characters, and a door that opens, waits and shuts. `character_physics_tests`: walls, slopes, steps of 0.3 and 0.6 m, ceilings, lifts. `scene_serializer_tests` and `linked_copies_tests`
for the new components. `editor_ui_tests` for the Inspector and the menus. `sample_project_tests`: the forest's trees are solid.

## Left out on purpose

- Ragdolls, vehicles, cloth and soft bodies. Jolt has them; each can be its own step when a game needs it.
- Joints (hinges, ropes). The next addition after phase 5.
- Characters that collide with their animated limbs. A capsule is what most games use for walking.
- Splitting a hollow or bent model into several hulls automatically. Until then: several Colliders on child objects.
- Clicking, snapping and measuring stay on `MeshBvh`: they need the exact shape you see, and work without a physics world.

## Sources

- [Jolt Physics](https://github.com/jrouwe/JoltPhysics): the README (features, license) and, at `v5.7.0`,
  [the architecture guide](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Docs/Architecture.md) (units, sensors, edges, threads),
  [HeightFieldShape](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Jolt/Physics/Collision/Shape/HeightFieldShape.cpp) (holes),
  [CharacterVirtual](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Jolt/Physics/Character/CharacterVirtual.h) (steps, staying on the floor),
  [the build options](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Build/CMakeLists.txt).
- [Box3D's announcement](https://box2d.org/posts/2026/06/announcing-box3d/): the alternative we looked at; its author still calls it an alpha.
