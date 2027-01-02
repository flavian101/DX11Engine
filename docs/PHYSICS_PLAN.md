# Collision and physics: the plan

Status: all five phases are built (see [Phase 1](#phase-1-as-built), [Phase 2](#phase-2-as-built), [Phase 3](#phase-3-as-built),
[Phase 4](#phase-4-as-built) and [Phase 5 as built](#phase-5-as-built)).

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

- **Collider**: the entity is solid. A shape: *Automatic*, box, sphere, capsule, hull (one tight wrapping), pieces (tight
  wrappings that follow the model, 16 at most or as many as one says) or the triangles (within 1 cm, or exactly), with an offset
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

*Automatic* means: a rock gets a hull, a box or sphere gets itself, a model that never moves gets its triangles (within 1 cm, see "How closely
and at what cost"), and one with a Rigid body gets pieces, because Jolt's triangle shapes are meant for things that stay put.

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
   **Done.**

## Phase 1 as built

| File | What it does |
|---|---|
| `physics/PhysicsShape` | Makes shapes: box, sphere, capsule, hull, triangles, ground, several together |
| `physics/ConvexPieces` | A model cut into a few pieces without hollows, for what falls (`convex_pieces_tests`) |
| `physics/PhysicsWorld` | The world: bodies, rays, swept balls, characters. With `PhysicsShape.cpp` the only place that knows Jolt |
| `scene/ColliderComponent.h` | The component |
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
| `physics/ShapeCache` | Keeps the shapes made of meshes, and their lines, between plays, and what each costs. Makes them on workers |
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
| `physics/Triggers` | Finds that out once a frame, after the characters have moved |
| `MoverComponent::trigger`, `stay` | The Trigger a Mover waits for, and how long it stays at the end after the last one left |

- **A game reads it in its own system**: `for (entt::entity who : RuntimeOf<TriggerComponent>(registry, id).entered)`. Systems added after the built-in ones see somebody enter in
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

## Phase 5 as built

| File | What it does |
|---|---|
| `physics/RigidBodyComponent.h` | Mass, gravity, damping, locked axes, "fast"; and while playing its speed, whether it rests, and a `push` a game can write |
| `physics/RigidBodies` | Which entities fall, and their Colliders put together as one shape |
| `PhysicsWorld::Step` | Steps of a 60th of a second, and where things are shown between them |
| `physics/PhysicsJobs.cpp` | Jolt's work on the engine's own workers, once 48 things or more are moving |
| `physics/DropToRest` | The editor's Drop to rest |

- **The same at any frame rate.** The world keeps up to one step ahead of the game and shows things between its last two steps. After a step,
  rays and characters meet things where they are seen, not where the next step will have them.
- **Several Colliders are one body.** Everything under a Rigid body falls with it: a table of a top and four legs. Exact triangles cannot fall, so
  tight pieces of them do (below). A thing under it with a Rigid body of its own is its own.
- **It may hang on anything.** Its place in the world comes from physics, and its own numbers are worked back from its parent.
- **Mass** is taken from the size (300 kg a cubic metre, light wood) unless one is given.
- **Lifts carry**: a crate stays within a millimetre of a moving lift, and somebody on the crate rides along. A Mover or a Rotator on the thing itself wins
  over its Rigid body.
- **The player pushes** with `strength` newtons (500): a crate of 37 kg goes along, one of a tonne does not move. Characters do not stop what rolls at
  them; it pushes them aside.
- **A Trigger can notice things too** (*Things that fall*): a plate that a crate holds down. Unless ticked it is characters only, as before.
- **A terrain is one body** now, not one for each tile. Jolt smooths the borders inside a body, so a ball rolls over them without a hop. Between two
  separate boxes a fast ball still hops a little (4 cm at 10 m/s).
- **Things at rest sink 5 mm** into each other at most, which keeps them from trembling (Jolt's own value is 20 mm).
- **Scattered things are solid near what falls** too, not only near characters.
- **Drop to rest** (Edit menu, Shift+End): the selection falls, tumbles and stays, as one undo step. It needs no Collider and adds none: things fall as
  tight pieces of what one sees (a rock: its hull), on what one sees. Something with a Collider uses that, so it lies as it will in the game. What has nothing to land on
  stays where it was. After 6 seconds of falling, what still rolls is slowed more and more. Scattered things count only when they are solid.
- **Tools > Colliders > Let the selection fall** gives each object a Rigid body, and a Collider where it has none.
- **A Scatter cannot fall.** What it places stands on other things, so it takes neither a Rigid body nor a Collider: its items have a *Solid* setting, and
  *Make object* turns one tree into an object that can fall.
- **A capsule may lie along x, y or z** (*Along*). Fitted to a model it stands upright however the file was made: many glTF files are built lying down.
- **View > Collision** draws a coarser net of the same shape where a model has too many edges (scanned or generated ones). Physics keeps every triangle.
- **What falls keeps its shape** (`physics/ConvexPieces`). One tight wrap round a statue with raised arms on a wide base is a cone. So the model is filled
  with about 30 000 small cubes, and the piece with the most air in its wrap is cut in two where that leaves the least, again and again; pieces that are
  as good as one go together again. Each piece is then the wrap of the model's own points, cut off exactly at the planes. A table becomes a top and four
  legs, a thing without hollows stays one piece, and there are never more than 16, or as many as *At most* says (up to 64). Models that are open from below (scanned ones) count as closed. The cavity of a
  house with thick walls is found as far as 16 pieces go; for a room somebody walks into, leave the Rigid body off (then it is its triangles).
  Measured in Release: 0.1 to 0.5 s for models of 200 000 to 800 000 triangles, once (`ShapeCache`), on a worker for the picture.
- **How closely and at what cost.** A character is tested against every triangle near it, and what it touches against each other, so it is not the size of a
  model that costs but how many triangles there are in one place. Measured in Release with models of The Hollow (`collision_benchmark`; the slowest of a
  hundred steps of a character that walks against it, one step a frame):

  | Model | Exactly as drawn | Within 1 cm | 16 wraps |
  |---|---|---|---|
  | Statue, 803 000 triangles, 9 m high | 36 ms, 12.4 MB, made in 1.2 s | 0.25 ms, 0.2 MB, made in 0.5 s | 0.07 ms, off by 6 cm (middle of all lines) |
  | Chest, 103 000 triangles, 1 m | 587 ms | 0.8 ms | 0.06 ms, off by 0.5 cm |
  | Staircase, 67 000 triangles, 13 m | 2.4 ms | 0.7 ms | 0.2 ms, off by 21 cm |
  | Wreck, 168 000 triangles, 33 m | 0.06 ms | 0.05 ms | 0.07 ms, off by 90 cm |

  Therefore *Within* (`ColliderComponent::tolerance`): the triangles may lie about so far from the drawn ones, 1 cm for a new Collider (of a small thing a hundredth of its size), 0 for exactly those.
  Scenes from before it stay exact. From about 3 cm on thin things (a plank, a railing) may get holes. What stands still is followed better by triangles than by any number
  of wraps; wraps are for what falls. A Scatter's items that are solid "exactly as they look" are within 1 cm too.
- **View > Collision costs** (`CollisionCosts`) lists what each shape costs, the ones that are dense in one place first, and **Simplify** gives the heavy ones (2 500 triangles and more in a cubic metre)
  the 1 cm. View > Collision draws those red. The whole of The Hollow: 23.4 MB made in 2.3 s with 4 heavy ones, simplified 5.3 MB in 1.2 s with none.
- **Not there yet**: shapes kept on the disk (they are made anew at each start of a program); telling a game what hit what. Triggers cover the first uses.

Measured in Release: 500 boxes take 0.7 ms a frame while they settle and 0.14 ms at rest. Ten boxes on each other are within 14 mm of their place after a
minute. Dropping 60 stones on a hill takes about 0.15 s. The play case of `edit_benchmark` (a 1025 x 1025 terrain with 379 000 scattered things, up to
3000 of them solid at a time, 500 boxes of 2 m in heaps, somebody walking): 38 ms to begin, 5.8 ms a frame in the first 5 seconds (12 at most),
1.6 ms once they lie still.

## Layers: who meets whom

`physics/PhysicsLayers`: everything solid is on one layer, and one table says of any two whether what is on them collides. Up to 16 layers. Four are always there:

| Layer | Who is on it without a choice | Does not meet at first |
|---|---|---|
| World | Colliders, the ground, scattered things | |
| Things | Rigid bodies | |
| Characters | Character controllers | Characters, Camera |
| Camera | nobody: a spring arm asks as this one what stops it | Characters |

- **A scene names a layer by its id** (`"layer": "barrier"` on a Collider, a character or a Scatter's item), which never changes; the name people read may. A layer the
  project does not have stays in the file, counts as the usual one, and is said once in the Console.
- **A Rigid body is on the layer of its first Collider**, as its friction is that one's. The ground is always World.
- **One table, not a list on every object**: there is one place to look when something passes through a wall.
- **Rays and sweeps say what stops them** (`LayerMask`): some layers by their ids, or whatever a layer meets. Without a word everything solid does, but no
  character: who asks what is solid does not mean who walks there. A mask that names layers finds the characters on them, too (`WithoutCharacters`, `OnlyCharacters`).
  `except` leaves one out: who strikes does not hit themselves, whatever they hang on the sword.
- **What a character does not meet is not there for it at all**: no wall, no ceiling over a step, no footing, no floor far below.
- **To Jolt each layer is three**: for what never moved, for what does, so two things that stand are never looked at, and for the characters on it.
- **The table of a running game does not change** (`ScenePhysics::Use` counts from the next start).
- **It belongs to the project**: the `.dxproject` has it under `game.physics` once something was changed, Build Game writes it into `game.json`, and a game asks for it at each
  start (`GameSystems::RegisterWithGame`).
- **View > Physics layers** (`PhysicsLayersWindow`): a tick for every two layers; new ones are added, renamed and removed there. In the Inspector a Collider, a character and a
  Scatter's solid item have the list *Layer*, a Trigger has *Only* (`inspector/LayerField`). A component of a game's own gets them with `.Layer` and `.Layers` in its description.
- **Everybody goes by the table**: a spring arm and what muffles a sound ask as *Camera*, particles that bounce as *Things*, and Drop to rest lets things fall as they will in the game.
- **A Trigger with *Only*** notices who is on one of those layers, among the characters and the things that fall it is set to notice.
- **Characters among themselves**: each takes a capsule along that searches find (`PhysicsWorld::Walker::found`): rays, sweeps, other characters. Ticked in the table, two stop
  each other, and neither pushes the other; who lands on somebody's head slides off, and the one below makes way. At first they pass each other, as before. Things that fall go through a character as they always did (it pushes them when it walks), and its own
  capsule is left out of everything it looks for itself.
- **Characters and the camera**: ticked, somebody between the camera and the player pulls the camera in; the one the arm hangs on never does. People muffle no sound and stop no
  particles, whatever the table says: sparks start inside somebody.

## Contacts: what hit what, and how hard

A game's own code reads them once a frame, after everybody moved, as it reads who entered a Trigger:

```cpp
for (const Contact& c : game.physics->Contacts())            // in a system at GameCode::AfterTriggers
    if (c.what != Contact::Ended && c.speed > 6.0f) Hurt(c.a, c.b, c.point, c.speed);
```

- **A list, no callbacks.** Jolt reports from many threads in the middle of a step, every triangle by itself. `physics/ContactBook` notes what is new while a step runs, and after it
  makes one entry of it for each two bodies, always in the same order.
- **`Began`, `Again`, `Ended`.** `Again` is a new blow between two that touch already: a crate tips over and slams down. Two that lie on each other, slide or roll make no
  entries; `Touching(entity)` says who touches it now.
- **Asleep still touches.** Jolt says "removed" when things fall asleep. That is not passed on; they are looked at again when one of them wakes.
- **`Ended` comes a twentieth of a second late.** Jolt loses sight of a thing that tips over for a step now and then, and it would begin and end all the time. Of what is removed, it comes
  at once.
- **`speed`** is how fast they came together at the place where they struck, before they held each other up: within 5 % of the sums at 20 to 240 frames a second. Jolt
  reports two bodies up to 2 cm early; they count from the step on that brings them together. Laid down gently it is up to 0.2 metres a second.
- **`push`** (kg metres a second, as `RigidBodyRuntime::push`) is what it took to stop them, a bounce included, reckoned for these two alone: that a heap lies on one of them it does not know.
- **Characters** are not in the simulation. What they touch is looked at after each move: landing, a wall, a crate, each other. `Again` is not for them.
- **The physics takes 60 steps a second**: where more frames are shown, some have no contacts; in a long frame there may be a `Began` and an `Ended` of the same two.
- **What it costs** (Release): a step of 1000 things that fall side by side 2 to 3 % more; in one tight heap about 5 % while it comes down, less than that once it is down. Nothing falls otherwise
  because of it, to the bit.

### Without code: Contact events

`ContactEventsComponent` (`physics/ContactEvents.h`) on a barrel, a floor, a character, a terrain, a Scatter, or on something that hangs on one of them (`ScenePhysics::SolidOf`): a list of
things that happen on a blow, each *From* so many metres a second on, *Only by* who is on some layers, and at most once in every *Pause*.

- **What it does is an `EventAction`** (`core/EventAction.h`): a sound, particles, a signal, keyframes. An animation event is one, too; both keep it with `EventActionJson`, do it with
  `game/EventActions` and draw it with `inspector/EventActionRows`. Whatever has one more occasion to offer takes those three.
- **How hard is heard.** *Full at* is the speed from which on a Sound is as loud as it is set; slower blows are quieter in proportion, and give off fewer particles.
  `SoundRuntime::Ask(how, where)` does it for a game's own code.
- **Where it struck** is where the sound is heard and the dust comes off, not the middle of the object: a floor is 40 m wide. A cone of particles stands on what was struck.
- **Of several blows in one frame** the hardest counts, once. How hard the last and the hardest were stands in `ContactEventsRuntime`, for game code.
- **Two that neither fall nor walk** do not strike each other: a door that a Mover shuts makes no blow against its frame.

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
square wide. `trigger_tests`: entering and leaving, quick characters, and a door that opens, waits and shuts.
`physics_layers_tests`: the table, its file, and every pair of kinds of things with the tick and without. `layers_in_game_tests`: who goes by it in a game.
`physics_layers_window_tests`: the window and the lists in the Inspector. `characters_meet_tests`: characters found by rays and sweeps, stopping each other, in a crowd, put into each
other; and that one alone walks to a hair as before. `contact_tests`: each blow once, with the right speed
at any frame rate, tipping over, asleep, removed, lifts, characters, a pile that is the same twice, and all of it in a scene. `contact_events_tests`: from how fast on, how loud, where, how often, by whom, whose blows, each thing it does. `contact_events_inspector_tests`. `falling_tests`: any frame rate, stacks, rolling, lifts, pushing. `rigid_body_tests`: the same in a scene. `drop_to_rest_tests`. `character_physics_tests`: walls, slopes, steps of 0.3 and 0.6 m, ceilings, lifts. `scene_serializer_tests` and `linked_copies_tests`
for the new components. `inspector_ui_tests` for the Inspector and the menus. `sample_project_tests`: the forest's trees are solid.

## Left out on purpose

- Ragdolls, vehicles, cloth and soft bodies. Jolt has them; each can be its own step when a game needs it.
- Joints (hinges, ropes). The next addition after phase 5.
- Characters that collide with their animated limbs. A capsule is what most games use for walking.
- Clicking, snapping and measuring stay on `MeshBvh`: they need the exact shape you see, and work without a physics world.

## Sources

- [Jolt Physics](https://github.com/jrouwe/JoltPhysics): the README (features, license) and, at `v5.7.0`,
  [the architecture guide](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Docs/Architecture.md) (units, sensors, edges, threads),
  [HeightFieldShape](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Jolt/Physics/Collision/Shape/HeightFieldShape.cpp) (holes),
  [CharacterVirtual](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Jolt/Physics/Character/CharacterVirtual.h) (steps, staying on the floor),
  [the build options](https://github.com/jrouwe/JoltPhysics/blob/v5.7.0/Build/CMakeLists.txt).
- [Box3D's announcement](https://box2d.org/posts/2026/06/announcing-box3d/): the alternative we looked at; its author still calls it an alpha.
