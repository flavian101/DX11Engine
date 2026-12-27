# What the engine is missing for a story game

Written while building the story of The Hollow, a small walkable scene, with the engine as it is at commit `6325992`. Each time the scene needed
something the engine does not have, it was written down here instead of being built. This is a list to choose from, not a plan: what gets built goes to
[ROADMAP.md](ROADMAP.md), and is removed from here once it exists.

*Importance*: 5 = a story game cannot do without it, 1 = nice to have. *Size*: small = days, medium = one or two weeks, large = more (estimates).
Where a part names files, `sc/` stands for `DXEngine/src/`. "Today" is the way round it: those used in The Hollow are listed first below, the others
follow from reading the code and were not tried.

## What The Hollow has to do instead

| The story wants | The scene does this | Missing |
|---|---|---|
| Music, wind, hooves, a bell that rings | Nothing. The bell only swings, and the hooves only raise dust | Audio |
| To say what happened, or to end with a title | It is told without words: a stag of light leads the way and three lost things rise | Text on the screen |
| The camera to show the valley at the end | The player's camera rises a few metres by keys on its Spring arm, and its field of view opens a little. It cannot turn to the valley or cut away | Nothing any more: a second camera with keys on `camera.priority` |
| Lanterns that light once somebody has passed | One Trigger with Keyframes for each waystone | Works well |
| "When all three lights are awake" | Three stones in a row in one passage, each opened by its own Trigger | Game logic |
| "Lead to a light that still sleeps, and to the passage when none does" | Nine Triggers in nests of Movers: up into place when a light has woken (and), down out of it when another has (not) | Game logic |
| A stag that leads and waits for the player | Eleven stags, one for each part of the way, laid by hand as position and rotation keys, heights taken from the terrain by a script. It does not wait: whoever stops too long finds it gone ahead | Characters that are not the player, paths |
| Lights that rise from the whole valley at the end | The emitter is always on, below the ground, and a Mover lifts it out | Nothing any more: keys on `particles.rate` |
| The hour and the sky to change at the end | They stay as they are. Only lamps change | Atmosphere in a place or on an event |
| A ghost that fades | It grows from nothing and shrinks again | Nothing any more: keys on `material.opacity` |
| To take the sword | Its ghost rises when the light wakes, and the sword stays where it is | Interact key |
| A stag that lights the ground, with antlers on its head | A lamp hung on the stag as its child; the antlers bound to the skeleton by a script outside the engine | Glow that lights, things on a bone |
| A boat that rocks on the waves | Keyframes with a Water disturber | Floating things |
| A horse that swims (second part, the vale) | An invisible floor 1.12 m below the surface and a Trigger above it, which the Animation states ask to choose the swimming clip | Swimming |
| A herd that runs to the player, waits, and runs on later | One entity inside another for each part of the way, as each Keyframes component waits for one Trigger and plays once. A script turned the places of the inner ones into the outer one's space | Keyframes in chapters; paths |
| Stepping stones a horse can cross | An invisible, slightly sloping box under each group, which rises with the stones: on the stones themselves the horse got stuck in the gaps between their rounded rims | See the small faults below |
| A cut-scene the player watches | A camera with keys on `camera.priority`. The player can ride on meanwhile, unseen | A player who stands still meanwhile |
| Water that begins to flow | The river is not drawn until its moment: its bed looks dry, and it is there at once | Keys for a river's flow |
| A whole second valley behind the mountains | Its groups have a View range | Nothing any more: `ViewRangeComponent` |

## Order to build in

1. *Done:* `camera.priority`, `particles.rate`, `particles.playing` and `material.opacity` can have keyframes ([ROADMAP.md](ROADMAP.md), A3). Three rows of the table above are
   solved by them; the scene itself still does it the old way.
2. **Text on the screen**, with fading to black.
3. **"When ... then ..." with facts**: the story's memory. Saving, tasks and the interact key build on it.
4. **Audio.** It adds the most to the mood of a scene like this one. It comes fourth only because it is large and nothing else waits for it.
5. **Who drives a character, following and paths**, for animals and companions.
6. **Atmosphere zones**: fog, exposure and colours by place or event.

## Small faults found on the way

Two were fixed, because they spoiled any scene with lamps, or with a character of several meshes, in it. The others were gone round in the scene.

* **Fixed: lamps lit nothing while the camera was outside their reach.** `ClusterIndexOf` in `common.hlsli` took the depth of a pixel as `1 / SV_Position.w`, but in a D3D11 pixel
  shader `w` is the depth itself. So a lamp's light was cut off along a straight line, or missing, when the camera stood further away than the lamp reaches. Test: `light_grid_render_tests`.
* **Fixed: characters made of several meshes lost pieces.** The importer kept only the bones of the mesh with the most of them, so a hood, a belt or
  a whole leg bound to other bones shrank to a point, and joints that are animated but move no vertices themselves were left out. The skeleton is now made of the bones of
  all meshes and the joints between them (`SkeletonProcessor`; test: `skeleton_import_tests`). Models are imported once more for it.
* **A character gets stuck in narrow gaps between round-edged stones.** Seen between stones that rise by 21 cm, with a step height of 55 cm. Probably a step
  is only found when there is level ground close behind the edge (`CharacterVirtual::ExtendedUpdate` in `PhysicsWorld::MoveCharacter`), and in the gap it meets the rim alone; not looked into.
* **A Rock whose Mesh renderer has an empty list of materials is not drawn, and nothing says so.** The rock only gets its own material when it has no Mesh
  renderer at all (`sc/scene/rock/RockComponent.cpp`). It can happen only in a file written by hand or by a tool, as here.
* **A Rock's `preset` in a scene file is only a name.** A file that says `"preset": "Slab"` and no numbers gives an ordinary boulder. A warning on loading, or
  filling in the preset's numbers, would say so.
* **Rigid bodies can wedge the player.** Barrels of 45 kg beside a rock stopped the horse for good (a character pushes with 500 N). In the scene they are lighter and
  stand off the way. A character that is stuck could push harder, or step up on what is low.

## What already works, and need not be asked for

Keyframes with a Timeline, Animation states and events, root motion, Movers, Rotators, Triggers, Rigid bodies, water with ripples, rain and waves, prefabs, material
graphs, glass, reflection probes, height fog, time of day, auto exposure, bloom, grading, blends between cameras, shadows of lamps, particle bursts and flipbooks.

Three facts decide what can be made without code today:

1. **Every Character controller gets the player's keys** (`sc/game/GameSystems.cpp:97`). A second character walks when the player walks, unless its speeds and look sensitivity are 0:
   then only root motion moves it, and nothing steers it. Animals need Keyframes, Movers, Rotators or root motion.
2. **A Trigger can start** a Mover, Keyframes (once in a game, `sc/game/KeyframesSystem.cpp`) and a value of Animation states. Through keys it starts and ends
   particles, gives the view to another camera and lets a thing fade. It cannot change the fog.
3. **Animation states and events can serve as a hidden director.** The pale horse at the end uses the simple form: its state changes on a Trigger, and events
   on its clips give off particles. In principle (not tried) an invisible animated model can do more: one Signal for each Trigger, states that remember which have
   come, and a last state whose clip starts Keyframes, bursts and signals of any entity at chosen moments (`sc/scene/animation/AnimationEvents.h`).

## All gaps, most important first

| Gap | Importance | Size |
|---|---|---|
| Audio (music, ambience, footsteps, voices) | 5 | large |
| Text and pictures on the screen (subtitles, hints, letters, title) | 5 | medium |
| Game logic without code: when X (and Y, and Z) then do A, wait, do B | 5 | medium |
| Cut-scenes: a camera for a place, one that looks at somebody, a player who stands still meanwhile | 4 | small |
| Values keyframes do not reach (a graph's numbers, the environment, waves, switches) | 4 | small |
| Characters that are not the player (who drives a Character controller) | 4 | small |
| Following a path (spline) | 4 | medium |
| Interact key: press E to read, take, open, mount | 4 | small |
| Time of day, fog, exposure, wind and colours that change in a place or on an event | 4 | medium |
| The camera goes through leaves and other things without a Collider | 4 | small |
| A thing that glows lights nothing around it | 3 | small |
| Kits of parts come in as one piece | 3 | small |
| Plants: no picture quality setting that thins them out (impostors and drawing the scene smaller are done) | 3 | small |
| Carry, mount, hang something on a bone | 3 | medium |
| Save games and checkpoints | 3 | medium |
| Respawn, kill areas, teleport | 3 | small |
| Scenes that remember what happened in them, and loading a world in parts (Scene doors are done) | 3 | medium |
| Pause, main menu, settings | 3 | medium |
| Gamepad and own keys | 3 | small |
| Scripts / a game's own code in the editor | 3 | large |
| Switching whole objects on and off, making new ones in the game | 3 | small |
| Cut-scene as one thing (sequencer) | 3 | large |
| Floating things (buoyancy) | 3 | medium |
| Swimming and being under water | 3 | medium |
| Animation layers, masks, additive clips | 3 | medium |
| Clips from other files | 3 | medium |
| Particles: soft edges, collision, trails, sub-emitters, starting on a Trigger | 3 | medium |
| Light shafts / volumetric fog | 3 | medium |
| Decals (moss, cracks, footprints, painted signs) | 3 | medium |
| Plants and cloth that move in the wind | 3 | small |
| Pathfinding (navigation mesh) | 2 | large |
| Objectives / quest list | 2 | small |
| Head look-at and feet on slopes (IK) | 2 | medium |
| Triggers: whom exactly, leaving, how long, how many | 2 | small |
| Rigid bodies on an event: wait, wake, get a push; and Keyframes on them | 2 | small |
| Ropes, hinges, hanging things, cloth | 2 | medium |
| Birds, fish, butterflies in a flock | 2 | small |
| Shadow limits and picture settings are not part of a scene or game | 2 | small |
| Pictures thrown by lights (cookies) | 1 | small |
| Other languages | 1 | small |
| Things that break | 1 | medium |

A game with fighting needs these on top. For a world that is only explored they do not matter, so they are kept apart:

| Gap | Size |
|---|---|
| Health and damage | small |
| Attacks: a weapon that hits during a part of its clip | medium |
| Stamina, and a dodge that cannot be hit | small |
| Lock-on: the camera and the character stay turned to an enemy | medium |
| Enemies that see, follow, attack and give up | large |
| Resting place: health back, enemies back, the place to return to | small |

Under "Read" are the pages that were opened while writing this (December 2026).

### Audio (music, ambience, footsteps, voices) (importance 5, large)

- **What is there:** No audio library or API in sc/, Editor/src, Game/src or DXEngine/CMakeLists.txt (links only assimp, meshoptimizer, DirectXTex, Jolt). docs/ROADMAP.md:656 'the engine has no audio yet', :558 'decided only when a game needs it'. Nearest: Project import already sorts .wav/.mp3/.ogg/.flac into 'sounds' (sc/assets/ProjectImport.cpp:218); animation events mark footsteps (sc/scene/animation/AnimationEvents.h).
- **Today:** None inside the engine. Music can only be played by another program beside the game.
- **Others:** Unreal: AudioComponent with attenuation. Unity: AudioSource + AudioListener. Godot: AudioStreamPlayer (flat) and AudioStreamPlayer3D (distance, direction, Doppler, heard from the camera).
- **Proposal:** SoundComponent {file, volume, pitch, loop, playing, 3D or flat, nearest/farthest distance, optional Trigger, group: music/effects/voices}; SoundSystem in src/game, stopped with Play. Listener = the camera CameraDirector shows. New AnimationEventDoes::Sound for hooves. Sound files join AssetReferences so Build Game packs them. Backend behind one door like Jolt: miniaudio (one file, public domain, decoders and 3D sound inside) or XAudio2 (part of Windows; needs X3DAudio and an own decoder). First step (flat + 3D loops, one-shots) is medium; groups, fades and reverb zones later.
- **Read:** https://dev.epicgames.com/documentation/unreal-engine/API/Runtime/Engine/UAudioComponent, https://docs.unity3d.com/Manual/class-AudioSource.html, https://docs.godotengine.org/en/stable/classes/class_audiostreamplayer3d.html, https://learn.microsoft.com/en-us/windows/win32/xaudio2/xaudio2-introduction, https://miniaud.io/

### Text and pictures on the screen (subtitles, hints, letters, title, fade to black) (importance 5, medium)

- **What is there:** No text or 2D pass in the picture outside the editor: ImGui is linked to DXEngineEditor only (docs/ROADMAP.md:26). sc/renderer/Passes has no UI pass; 'UIVertexInput' (assets/shaders/common.hlsli:453) is a dead struct (docs/ISSUES.md I-30). Game.exe shows words only in the loading bar (sc/app/LoadingOverlay.cpp, a small window of its own) and in a Windows message box (Game/src/GameApp.cpp, Complain).
- **Today:** Text painted into a PNG on a quad with an Unlit material: as a sign or page in the world, or as a child of the Camera about 0.5 m in front of it, shown by Keyframes 'mesh.visible' (Hold keys) on a Trigger. It is in the 3D picture: exposure, bloom and near walls affect it, opacity cannot be keyed. A fade should be possible by colour (not tried): an Additive Unlit material keyed to black disappears, and a Multiply Unlit quad keyed from white to black darkens everything but the particles. It does not fit itself to the window's shape.
- **Others:** Unreal: UMG widgets. Unity: UI Toolkit. Godot: Control nodes, and Label3D for words in the world.
- **Proposal:** ScreenTextComponent {text, size, colour, place on the screen, alignment, fade in/out, seconds, optional Trigger} and ScreenImageComponent {picture, place, opacity}; both keyable (opacity). A ScreenPass after the tone mapping and anti-aliasing. Glyphs in an atlas from a .ttf in the project with stb_truetype (already in vendor/imgui as imstb_truetype.h); Direct2D would need the BGRA flag that D3D11Device.cpp:379 does not set. Same component with 'in the world' = Label3D. The editor shows it in Play and in a preview.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/umg-ui-designer-quick-start-guide?application_version=4.27, https://docs.unity3d.com/Manual/UIElements.html, https://docs.godotengine.org/en/stable/tutorials/ui/index.html, https://docs.godotengine.org/en/stable/classes/class_label3d.html, https://learn.microsoft.com/en-us/windows/win32/direct2d/direct2d-and-direct3d-interoperation-overview

### Game logic without code: when X (and Y, and Z) then do A, wait, do B (importance 5, medium)

- **What is there:** A Mover, Keyframes or animation value waits for exactly ONE Trigger, 'is somebody in it' (sc/game/Triggers.cpp:139; Components.h MoverComponent::trigger; KeyframesComponent.h trigger). A Trigger starts Keyframes once and never again (sc/game/KeyframesSystem.cpp:27); only an Animation event or code plays them again. No counters, variables, delays or resets in a scene. Nearest: Animation events that do something (3 kinds: particles, a signal, keyframes; AnimationEvents.h:25) and Animation states' conditions.
- **Today:** (1) Several Movers/Keyframes on one Trigger already run together; a delay is a Hold key at the start of a track. (2) AND in space: three stones in a row, each opened by its own Trigger. Or a Trigger inside Movers that carry it into its place ("and") or away from it ("not"). The Hollow does both. (3) The hidden director made of Animation states and events (above), not tried. (4) A dropped Rigid body that lands in a second Trigger with 'things' on makes a chain with a delay.
- **Others:** Unreal: Level Blueprint / Blueprints. Unity: UnityEvent and Visual Scripting. Godot: signals connected in the editor.
- **Proposal:** Two components. FactsComponent on one entity: named yes/no and numbers with start values (the story's memory; save games and quests read it). WhenComponent: a list of conditions (somebody enters/is in/leaves Trigger; key pressed; fact is/above; Keyframes ended; game begins; after N s), all or any, once or every time; then a list of actions, each with a delay: play/stop/restart Keyframes, move a Mover out/back, emit or switch particles, fire a signal, set/add a fact, show text, play a sound, switch camera, switch an entity on/off, load a scene. Actions share one table with Animation events (AnimationEventDoing) so each new feature adds one entry for both. Runs after Triggers. Copies follow ids like Triggers::Copied. No node graph at first; NodeCanvas could show it later.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/level-blueprint-in-unreal-engine, https://dev.epicgames.com/documentation/en-us/unreal-engine/blueprints-visual-scripting-in-unreal-engine, https://docs.unity3d.com/ScriptReference/Events.UnityEvent.html, https://docs.unity3d.com/Packages/com.unity.visualscripting@1.9/manual/index.html, https://docs.godotengine.org/en/stable/getting_started/step_by_step/signals.html

### Cut-scenes: a camera for a place, one that looks at somebody, a player who stands still meanwhile (importance 4, small)

- **What is there:** CameraDirector blends whenever the camera with the highest priority is another one (sc/game/CameraDirector.cpp), and 'camera.priority' can have keyframes: 0, 2000 and 0 again on a Trigger, with keys for the place and the rotation, is a whole cut-scene. The view drops roll (CameraDirector::Write). While it lasts the player still walks by the keys, and the way back takes the blend time of the player's own camera.
- **Today:** The direction must be keyed by hand: no camera follows somebody with its eyes. For a place with its own view, one Trigger with Keyframes gives the view, but only once in a game, and not back when somebody leaves.
- **Others:** Unreal: Set View Target with Blend. Unity: Cinemachine picks and blends virtual cameras. Godot: Camera3D.make_current().
- **Proposal:** CameraZoneComponent (while somebody is in this Trigger this camera wins), LookAtComponent for cameras, a switch 'the player does not move meanwhile' on the camera, and a blend time for giving the view back.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/BlueprintAPI/Game/Player/SetViewTargetwithBlend, https://docs.unity3d.com/Packages/com.unity.cinemachine@3.1/manual/index.html, https://docs.godotengine.org/en/stable/classes/class_camera3d.html

### Values keyframes do not reach (a graph's numbers, the environment, waves, switches) (importance 4, small)

- **What is there:** The full list is in sc/scene/keyframes/KeyframeProperties.cpp (BuiltIn): position, rotation, scale, light colour/brightness/range, camera field of view and priority, mesh visible, material colour/glow/glow power/opacity, particle rate and playing, animator speed. KeyframeProperties::Register exists but nobody calls it. A graph's named numbers (Dissolve's Amount), Rotator speed, wave height and the environment are not there.
- **Today:** A Mover or a second object for most of it. A material graph that says its own opacity does not fade by 'material.opacity': its graph has the last word.
- **Others:** Unity Timeline, Godot's AnimationPlayer (any property, method calls, audio tracks) and Unreal's Sequencer can key nearly every property.
- **Proposal:** rotator.speed and water waves height: an entry each. A material graph's named numbers (material.graph.<id>) are more work: a property has one fixed id, so the table must first learn properties that depend on the graph (Material::SetGraphValue is there). Restarting Keyframes on every entry: a 'each time' switch beside the Trigger.
- **Read:** https://docs.unity3d.com/Packages/com.unity.timeline@1.8/manual/index.html, https://docs.godotengine.org/en/stable/tutorials/animation/animation_track_types.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematics-and-movie-making-in-unreal-engine

### Characters that are not the player (who drives a Character controller) (importance 4, small)

- **What is there:** CharacterControllerSystem gives the same PlayerInput to every controller: sc/game/GameSystems.cpp:97. There is no field that says who drives one, no AI component, no following.
- **Today:** Animals without a Character controller: Keyframes along a hand-laid way, a Rotator with the animal as an off-centre child (a circle), or Root motion. They do not feel the ground, and Triggers do not notice them unless they carry a falling Rigid body. Or (not tried) a Character controller with walk, run, jump and look at 0 and Root motion on its model: it feels ground and walls, but goes only where its clips go.
- **Others:** Unreal: a Controller (player or AI) possesses a Character. Unity: a NavMeshAgent or a script moves it. Godot: a script on CharacterBody3D.
- **Proposal:** CharacterControllerComponent::drivenBy {Player, Nobody, Game}: default Player, so old scenes are the same. StepCharacter already takes any PlayerInput, so FollowComponent (somebody, keep this far, run when farther than, only in/after a Trigger) and WalkPathComponent can write a wish each frame. Animation states then choose walk and run by themselves. Depends on nothing; it is the base for follow, path and navmesh.
- **Read:** https://docs.unity3d.com/Packages/com.unity.ai.navigation@2.0/manual/index.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/navigation-system-in-unreal-engine

### Following a path (spline) (importance 4, medium)

- **What is there:** No path or spline component. The only spline is inside rivers: centripetal Catmull-Rom (sc/scene/water/RiverShape.cpp:35) with points edited in the viewport (RiverComponent::points).
- **Today:** Keyframes with Smooth position keys pass through their points without corners; the turning must be keyed too, speed is uneven and heights over terrain must be typed in. A Rotator parent makes circles.
- **Others:** Unreal: Spline components. Unity: Splines package (animate along a spline). Godot: Path3D + PathFollow3D (progress along the curve).
- **Proposal:** PathComponent {points, closed} with the River's handles for editing, and FollowPathComponent {path, speed, loop/there and back/once, turn along it, stay on the ground, start on Trigger, stop at the end}. Works on any entity (fireflies, a boat, a camera, a bird) and, with drivenBy, on a character. Share the curve code with RiverShape.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/blueprint-splines-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.splines@2.7/manual/index.html, https://docs.godotengine.org/en/stable/classes/class_pathfollow3d.html

### Interact key: press E to read, take, open, mount (importance 4, small)

- **What is there:** PlayerInput has only move, run, jump, crouch, look, zoom (sc/game/PlayerInput.h); GameInput reads fixed keys (sc/game/GameInput.cpp). No component reacts to a key.
- **Today:** Everything happens by walking near (Triggers). 'Press' can be faked by a small Trigger in the air that must be jumped into, or (not tried) by Animation states that ask for both 'Jumped' and 'in a Trigger', so that Space is the key.
- **Others:** Unreal: Enhanced Input actions. Unity: Input System actions. Godot: named input actions.
- **Proposal:** PlayerInput::use (E); InteractComponent beside a Trigger: hint text, 'must look at it', once/again; it answers WhenComponent, or Movers/Keyframes may ask 'and the key'. Hint needs screen text.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/enhanced-input-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.inputsystem@1.11/manual/index.html

### Time of day, fog, exposure, wind and colours that change in a place or on an event (importance 4, medium)

- **What is there:** SceneEnvironment belongs to the scene, one for all (sc/scene/SceneEnvironment.h); while a game runs nothing writes it (Scene::SetEnvironment is called only by the editor and the loader) and it has no keyframe properties. No volumes: search 'post process volume' finds nothing. Reflection probes are the only local lighting. A new procedural sky is baked on a worker (SceneEnvironmentSync.h:92).
- **Today:** Local mood only: Keyframes on lights (a fill light that turns blue), mist from particles, big emissive things. Sun and moon lights are overwritten by the time of day while dayNight is on; with dayNight off a directional light can be keyed like any light, but sky and fog stay.
- **Others:** Unreal: Post Process Volumes with priority, blend radius and weight. Unity URP: Volumes. Godot: WorldEnvironment, FogVolume.
- **Proposal:** AtmosphereZoneComponent on an entity with a Trigger-like shape: only the values that are ticked (fog, exposure, grading, bloom, wind, time of day), weight by distance over 'blend' metres or over seconds after a Trigger; the system mixes them over the scene's own each frame and hands the renderer the result, the saved environment is untouched. Fog, exposure and grading cost nothing to change. Time of day needs the sky baked in steps (for example every quarter hour), so it is a second step.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/post-process-effects-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.render-pipelines.universal@17.0/manual/Volumes.html, https://docs.godotengine.org/en/stable/tutorials/3d/environment_and_post_processing.html, https://docs.godotengine.org/en/stable/tutorials/3d/volumetric_fog.html

### The camera goes through leaves and other things without a Collider (importance 4, small)

- **What is there:** The Spring arm sweeps a ball against Colliders (sc/game/GameSystems.cpp:262). Leaves, small plants and a Scatter's items that are not solid have none, so they can fill the whole picture: running from the camp to the square in The Hollow, a palm's leaves do. Nothing fades what stands before the camera.
- **Today:** Keep plants with big leaves two or three metres from where people walk.
- **Others:** Fading out what is close to the camera or between it and the character, with a dither pattern in the material, is the usual way (general knowledge, no page checked).
- **Proposal:** A distance in the Camera ("things nearer than this fade", 0 = off, so old scenes stay as they are) and a dithered cut-out in the pixel shaders: no sorting, and the shadows stay whole. As a second step, fade what lies between the camera and what its Spring arm follows.

### A thing that glows lights nothing around it (importance 3, small)

- **What is there:** Emissive light is added to the thing's own picture (docs/LIGHTING.md, ShadeSurface) and to the bloom. It does not reach other surfaces, except through a Reflection probe captured near it.
- **Today:** A point light as a child of each glowing thing, with keys of its own for its strength. In The Hollow each stag, gift and lantern has its own.
- **Others:** Unreal's Lumen and Godot's SDFGI carry it; Unity bakes it into light maps (general knowledge, no page checked).
- **Proposal:** Not global light. A switch "gives light" on the Mesh renderer: the engine makes a point light in the middle of the mesh with the material's glow colour, and a strength and a reach that can be set. It follows the mesh, its glow keys and its visibility. With things on a bone (below), a lantern in a hand works too.

### Kits of parts come in as one piece (importance 3, small)

- **What is there:** Importing merges meshes of the same material (`optimizeMeshes` in sc/assets/model/ModelLoadOptions.h is on, with OptimizeMeshes and OptimizeGraph in ModelLoader.cpp:568). A kit of seven castle walls or four ferns becomes one mesh that can only be placed whole.
- **Today:** The kits for The Hollow were cut into one glTF file for each piece by a script outside the engine.
- **Others:** Unity and Unreal can keep a file's meshes apart and place each (general knowledge, no page checked).
- **Proposal:** An import setting "Keep the parts apart" for each model: a new field in ModelImportSettings (the .import file) and in the editor, and a flag of its own in the loader, since `optimizeMeshes` also switches the reordering for the GPU (ModelPostProcessor.cpp:30). Then in the Content browser the model opens to its parts, each of which can be dragged into the scene or given to a Scatter: `model.gltf#part/fort_gate`, the same form as `#material/0`.

### Plants: no picture quality setting that thins them out (importance 3, small)

- **What is there:** Levels of detail for every mesh, distances for each Scatter item, and pictures in place of far plants (impostors: docs/ROADMAP.md, Scatter, "Pictures far away"). No occlusion culling; a whole place can be left out from afar by hand (View range: docs/ROADMAP.md, Cameras and the game). The scene can be drawn smaller than the picture (Render scale: docs/LIGHTING.md, "Drawing the scene smaller"), kept in game.json. A game has no picture quality setting that thins out plants, and a player cannot change the render scale in the game.
- **Today:** Fewer and nearer plants. In The Hollow the new ferns and flowers alone cost 1 to 4 ms of a frame of about 40 ms (Quadro P520, 1920x1080), before they were thinned out.
- **Others:** Impostors, occlusion culling and a foliage quality setting are common in Unreal and Unity (general knowledge, no page checked).
- **Measured** before there were impostors (Quadro P520, 1920x1080, quickest GPU time, the mean of the views; what is left out costs nothing here, so these are the most each could save):

  | Left out | The Hollow, 11 views at eye height (29.8 ms) | `frame_benchmark`'s forest, 9 views (16.4 ms) |
  |---|---|---|
  | Tiles of plants hidden by the ground and solid objects | nothing measurable | 0.8 ms |
  | The same, and hidden objects and ground | 0.4 ms | 0.9 ms |
  | Every hidden plant by itself, hidden by plants too | 0.6 ms | 3.2 ms |
  | Plants further than 60 m (120 m) | 1.1 (0.1) ms | 4.8 (3.9) ms |

  With 70 % of the width and height three views of The Hollow took 22.2 instead of 34.3 ms: there the pixels are the cost, not what is drawn. The impostors since then: 2.5 ms less in the forest, 0.4 ms in The Hollow.
- **Proposal:** A density factor for Scatters that do not matter to the game (grass, ferns, flowers). Occlusion culling after that: with tiles of 32 m it finds little, and plant by plant it needs the graphics card to do it.

### Carry, mount, hang something on a bone (importance 3, medium)

- **What is there:** Scene::SetParent exists but no system reparents during a game; no component places an entity at a bone (Root motion reads one, only to move its own entity). A character pushes Rigid bodies ('strength') but cannot hold one.
- **Today:** A thing is a child of the player from the start, shown by Keyframes mesh.visible when the original in the world is hidden by the same Trigger: reads as 'picked up'. It follows the body, not the head.
- **Others:** Godot: BoneAttachment3D. Unreal: sockets. Unity: parenting to the bone's Transform.
- **Proposal:** AttachToBoneComponent {animator, bone, offset}: written after AnimationSystem from the pose (small). Then CarryComponent (while carried: no Rigid body, follows a point; put down) on the interact key, and MountComponent (hands the player's input and camera to another Character controller), which needs 'drivenBy'.
- **Read:** https://docs.godotengine.org/en/stable/classes/class_boneattachment3d.html

### Save games and checkpoints (importance 3, medium)

- **What is there:** No save of a running game: runtime state is never saved by design (MoverRuntime, KeyframesRuntime ... 'never saved'). Nearest: SceneSnapshot::Take (sc/scene/SceneSnapshot.h), the whole scene as text for Play/Undo. Game.exe always begins the start scene anew.
- **Today:** Keep the story short enough for one sitting.
- **Others:** Unreal: SaveGame objects in slots. Unity: PlayerPrefs for small values, the rest by hand. Godot: nodes in a group write themselves to a file.
- **Proposal:** CheckpointComponent on a Trigger. Saved: the scene's name, the player's place, FactsComponent, and for each Mover/Keyframes/Trigger/Rigid body by Uuid a small runtime record (a 'saveState/loadState' pair in ComponentType, null = nothing). File in the user's Saved Games folder; Continue at start. Needs facts; menus to choose a slot.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/saving-and-loading-your-game-in-unreal-engine, https://docs.unity3d.com/ScriptReference/PlayerPrefs.html, https://docs.godotengine.org/en/stable/tutorials/io/saving_games.html

### Respawn, kill areas, teleport (importance 3, small)

- **What is there:** No respawn, kill or teleport component. A character that falls where nothing is solid stops at the height it last stood at (sc/scene/Components.h, CharacterControllerComponent comment); a Rigid body falls until it is 10 000 m down and is left there (sc/physics/PhysicsWorld.cpp:369). The engine copes with a jump over 5 m in a frame (sc/game/Triggers.cpp kJump).
- **Today:** Close edges with invisible Colliders or steep banks; put a Mover lift where one could be stuck.
- **Others:** Unity and Godot do it in the callback of a trigger / Area3D; Unreal with Trigger Volumes and Blueprint.
- **Proposal:** TeleportComponent beside a Trigger {to: an entity, whom, turn as it stands, fade}. With 'to: the last checkpoint' it is respawn. Resets the character's runtime (speed, stepLag) and calls Camera Cut.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/trigger-volume-actors-in-unreal-engine, https://docs.unity3d.com/ScriptReference/MonoBehaviour.OnTriggerEnter.html, https://docs.godotengine.org/en/stable/classes/class_area3d.html

### Scenes that remember, and loading a world in parts (importance 3, medium)

- **What is there:** A Scene door leads to another scene, with a fade and a loading picture ([ROADMAP.md](ROADMAP.md), "Scene doors"). Nothing goes along but who plays: each scene starts anew
  every time it is entered, so a door that was opened is shut again and the character is the other scene's own. A scene is loaded whole while the screen is covered; both scenes' models are in memory for that moment.
- **Today:** Let a scene's changes not matter to the others, or keep one-way ways one-way.
- **Others:** Unity: SceneManager.LoadSceneAsync (single or additive). Godot: change scenes. Unreal: Level Streaming with volumes.
- **Proposal:** The small runtime record that save games need (see Save games and checkpoints), kept per scene while the game runs, and the facts, which belong to the game and not to a scene. Loading parts of a
  world while it is played: separate and large, not needed for a small game.
- **Read:** https://docs.unity3d.com/ScriptReference/SceneManagement.SceneManager.LoadSceneAsync.html, https://docs.godotengine.org/en/stable/tutorials/scripting/change_scenes_manually.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/level-streaming-overview-in-unreal-engine

### Pause, main menu, settings (importance 3, medium)

- **What is there:** GameRuntime has Start/Stop/Update but no pause or time scale (sc/scene/GameRuntime.h). Escape lets the mouse go, again: quits (Game/src/GameApp.cpp:93-97). game.json knows the title, the start scene, the window and how the picture is drawn (sc/game/GameProject.h); Alt + Enter is the only setting a player can change.
- **Today:** None. Title picture and ending words as 3D objects in the scene.
- **Others:** Unity: Time.timeScale. Godot: SceneTree.paused with a process mode per node. Unreal: UMG menus.
- **Proposal:** GameRuntime::SetTimeScale (0 = pause; the host also stops animation, particles and water clocks). A built-in small menu in Game.exe (Continue, sound, mouse speed, quality, Quit) once screen text exists; scene-made menus later with ScreenButton.
- **Read:** https://docs.unity3d.com/ScriptReference/Time-timeScale.html, https://docs.godotengine.org/en/stable/tutorials/scripting/pausing_games.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/umg-ui-designer-quick-start-guide?application_version=4.27

### Gamepad and own keys (importance 3, small)

- **What is there:** No XInput or GameInput API, only Input::IsKeyPressed and the mouse (sc/game/GameInput.cpp:19-39, fixed keys). ROADMAP.md:548 plans named, rebindable actions.
- **Today:** Outside tools that turn a pad into keys.
- **Others:** Unreal: Enhanced Input. Unity: Input System. Godot: controllers through SDL 3.
- **Proposal:** XInput in platform/windows, merged into PlayerInput::Read (left stick move with analogue amount, which StepCharacter already accepts; right stick look as speed x dt; A jump, X use). Then a table action -> keys in game.json.
- **Read:** https://learn.microsoft.com/en-us/windows/win32/xinput/getting-started-with-xinput, https://docs.godotengine.org/en/stable/tutorials/inputs/controllers_gamepads_joysticks.html, https://docs.unity3d.com/Packages/com.unity.inputsystem@1.11/manual/index.html

### Scripts / a game's own code in the editor (importance 3, large)

- **What is there:** No script language. A game's code is C++ in its own exe (IGameSystem, ComponentRegistry.h:17 'A game registers its own'), but the Editor registers only the built-in systems (Editor/src/EditorLayer.cpp:29), so Play does not run a game's own ones and their components are unknown in the editor.
- **Today:** Change the engine's source, or the no-code pieces above.
- **Others:** Unreal: Blueprints/C++ modules. Unity: C#, Visual Scripting. Godot: GDScript, C#.
- **Proposal:** First 'When' + facts, which cover small stories. Then either a game DLL with one entry (register components, properties, systems) loaded by Editor and Game, or Lua on entities (ScriptComponent with onStart/onUpdate/onEnter). The DLL is smaller and fits the style; reload only while not playing.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/blueprints-visual-scripting-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.visualscripting@1.9/manual/index.html, https://docs.godotengine.org/en/stable/tutorials/scripting/index.html

### Switching whole objects on and off, making new ones in the game (importance 3, small)

- **What is there:** No 'active' flag on an entity (search: none); mesh.visible hides one mesh, not its children, light, Collider or particles. No component places a prefab while the game runs; Prefab::Place exists for code (sc/scene/prefab/Prefab.h:52).
- **Today:** A Mover that lifts the whole thing out from below the ground (+34 m in The Hollow), or sinks it, one Trigger for many.
- **Others:** Unity: GameObject active + Instantiate. Godot: visible/process mode, instancing scenes. Unreal: spawn and destroy actors.
- **Proposal:** SwitchedOffComponent (tag, applies to what is under it): extraction, lights, physics, particles, triggers and keyframes skip it; actions 'on/off' in When and a keyable 'entity.on'. PlacePrefab as an action later.
- **Read:** https://docs.unity3d.com/ScriptReference/Object.Instantiate.html

### Cut-scene as one thing (sequencer) (importance 3, large)

- **What is there:** Keyframes are per entity; ROADMAP.md:638 'not in A3: a sequence that cuts between cameras and characters'. The Timeline shows one entity. No depth of field (ROADMAP.md:1574) or letterbox.
- **Today:** Several Keyframes that wait for one Trigger, all with the same length, each with its own Hold keys; the invisible director clip for characters' signals.
- **Others:** Unreal: Sequencer. Unity: Timeline. Godot: AnimationPlayer with property, method and audio tracks for many nodes.
- **Proposal:** SequenceComponent: a list of {at second, action, target} (the table of 'When') plus camera shots, and a Timeline view that shows all taking part, one under the other. Keyframes stay with their entities. Needs camera switching and 'When' first; worth it only for longer scenes.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/cinematics-and-movie-making-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.timeline@1.8/manual/index.html, https://docs.godotengine.org/en/stable/tutorials/animation/animation_track_types.html

### Floating things (buoyancy) (importance 3, medium)

- **What is there:** Planned, not built: docs/WATER_PLAN.md:94-101 (FloatsComponent); ROADMAP.md:913 'no buoyancy, swimming'. All parts exist: WaterQuery::HeightAt, WaterWaves::LiftAt, Jolt's ApplyBuoyancyImpulse. A Rigid body falls to the lake's bed.
- **Today:** Keyframes or a slow ping-pong Mover (height) with a child that rocks by rotation keys: a boat that bobs; it does not answer to touch. WaterDisturber gives it rings.
- **Others:** Unreal: Water Buoyancy component (pontoons). Unity/Godot: scripts and add-ons (WATER_PLAN).
- **Proposal:** As planned: FloatsComponent on a Rigid body. Add a cheap FloatsOnWater mode without physics (height and tilt from three points), for scenery and for path followers.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/water-buoyancy-component-in-unreal-engine, https://jrouwe.github.io/JoltPhysics/class_body.html

### Swimming and being under water (importance 3, medium)

- **What is there:** The character walks on the bed of a lake (docs/WATER_PLAN.md:20); no underwater look; planned as phase 5 (:143-146).
- **Today:** Make the lake shallow where one can walk (under the horse's chest) and stop deep water with invisible Colliders. Or, as in The Hollow: an invisible floor (a box Collider) so far below the surface that the back stays dry, a Trigger above it, and a state with a swimming clip in the Animation states that lasts while somebody is in the Trigger. It swims as fast as it walks and runs, and cannot dive.
- **Others:** Usually a movement mode of the character controller plus a fog/post volume (WATER_PLAN phase 5; no page checked).
- **Proposal:** CharacterControllerComponent swims: off by default; past a depth it floats at WaterQuery + LiftAt, slower, Space up; an animation source 'InWater'. The look: a fog override when the camera is below the surface, the first user of AtmosphereZone.

### Animation layers, masks, additive clips (importance 3, medium)

- **What is there:** ROADMAP.md:622 'not in A2: layers and masks'. AnimationStatePlayer blends whole poses; no bone mask in the sources.
- **Today:** Clips that already hold the combination; a separate model for the moving part.
- **Others:** Unity: Animation Layers with masks and additive blending. Unreal: layered blend per bone. Godot: AnimationTree filters.
- **Proposal:** A second list of states in AnimationStates (layer: name, first bone + how far the mask fades down, weight by a value, on top/additive). AnimationPose::Blend gets a weight per bone. Lets a horse turn its ears or neck while it walks.
- **Read:** https://docs.unity3d.com/Manual/AnimationLayers.html

### Clips from other files (importance 3, medium)

- **What is there:** ROADMAP.md:621 'not in A2: clips from another file than the model's (as Mixamo gives them)'. An Animator's clips come from its one model; tracks are matched to bones by name.
- **Today:** Join model and clips in Blender (one glTF/FBX with several actions) before importing.
- **Others:** Unity, Unreal and Godot import animation-only files and retarget between skeletons (Godot: RetargetModifier3D; others from general knowledge).
- **Proposal:** AnimatorComponent::clipFiles: more models whose clips are added under 'file: clip' when the bone names fit (a warning lists what does not). Same skeleton first, retargeting later. Model cache already keeps clips.
- **Read:** https://docs.godotengine.org/en/stable/classes/class_skeletonmodifier3d.html

### Particles: soft edges, collision, trails, sub-emitters, starting on a Trigger (importance 3, medium)

- **What is there:** ROADMAP.md:589 'P5 (not done): soft particles'; flags z, w reserved (sc/particles/ParticleRenderPack.h:41). ParticleEmitterComponent has no trigger; the simulation knows no surfaces, trails or children (sc/particles/ParticleSim.h). Limit of 100 000 per emitter.
- **Today:** Start: Animation event burst, or move the emitter in with a Mover. Hard edges of mist: keep big puffs off the ground, small alpha. Trail: a high rate on something that moves (particles stay in the world).
- **Others:** Unity: Collision, Triggers, Sub Emitters modules, ParticleSystem.Play. Godot: collision shapes and sub-emitters. Unreal: Niagara.
- **Proposal:** Soft edges first (depth copy t43 exists for glass; one distance in render settings). Trigger id on the emitter as Movers have. Ground collision against the terrain's height only (cheap). Ribbons later.
- **Read:** https://docs.unity3d.com/Manual/PartSysTriggersModule.html, https://docs.unity3d.com/Manual/PartSysCollisionModule.html, https://docs.unity3d.com/ScriptReference/ParticleSystem.Play.html, https://docs.godotengine.org/en/stable/tutorials/3d/particles/collision.html, https://docs.godotengine.org/en/stable/tutorials/3d/particles/subemitters.html

### Light shafts / volumetric fog (importance 3, medium)

- **What is there:** Fog is analytic height fog per pixel (common.hlsli ApplyFog:874); ROADMAP.md:846 'No volumetric light shafts'. No light scatters in the air.
- **Today:** Fake shafts: a few crossed cones/quads with an additive or blended unlit gradient from a material graph (Fresnel, Noise, Move UV), dust particles inside.
- **Others:** Unreal: Volumetric Fog. Godot: volumetric fog and FogVolume.
- **Proposal:** No compute shaders in the RHI (WATER_PLAN.md phase 6), so: a half-size pass that marches the view ray 16-24 steps through the sun's cascades and marked spot/point lights with shadows, blurred by depth, off by default in SceneFog ('shafts' strength). LightComponent::inFog as opt-in. Fits after AO, before transparent things.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/volumetric-fog-in-unreal-engine, https://docs.godotengine.org/en/stable/tutorials/3d/volumetric_fog.html

### Decals (moss, cracks, footprints, painted signs) (importance 3, medium)

- **What is there:** No decal code; only a TODO comment (sc/RHI/D3D11/D3D11Pipeline.cpp:169). Terrain has painted layers, not single pictures.
- **Today:** A thin quad with a cut-out or blended material a centimetre above a flat surface; painted terrain layers.
- **Others:** Unreal: Decal Actor/materials. Unity URP: Decal renderer feature. Godot: Decal node.
- **Proposal:** DecalComponent {material, size, depth, fades with angle, order}. Forward renderer: put boxes into the existing light clusters and blend them from one atlas/array into the Surface before ShadeSurface, in one function that both EvaluateSurface (rocks, models) and Terrain.ps.hlsl (which builds its own Surface) call, so everything gets them and the lighting is right.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/decal-materials-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.render-pipelines.universal@17.0/manual/renderer-feature-decal.html, https://docs.godotengine.org/en/stable/tutorials/3d/using_decals.html

### Plants and cloth that move in the wind (importance 3, small)

- **What is there:** The scene's wind reaches only particles (sc/scene/SceneEnvironment.h:176); no vertex shader reads it; 'moving vertices' is not in material graphs yet (ROADMAP.md, Material graph: Not yet); SCATTER_PLAN.md:97 left wind out. Trees and grass stand still.
- **Today:** Drifting leaves and mist as particles; single hanging things swing by looped rotation Keyframes.
- **Others:** Unity: Wind Zones for trees. Unreal and Godot: vertex offset in the material/shader.
- **Proposal:** Material switch 'moves in the wind' {strength, stiffness, height it starts at}: vertex shader variant bends by world position, time and scene wind; the same in ShadowCaster.vs and the motion vectors. Works for Scatters (instanced). WindZone via AtmosphereZone.
- **Read:** https://docs.unity3d.com/Manual/class-WindZone.html

### Pathfinding (navigation mesh) (importance 2, large)

- **What is there:** No navmesh, A* or steering in the sources; the vendored Jolt has none. Nearest: TerrainQuery::HeightAt, ScenePhysics::Raycast (sc/physics/ScenePhysics.h:50), Colliders as the source of geometry.
- **Today:** Hand-laid ways (Keyframes) that avoid obstacles; keep companions on open ground.
- **Others:** All three bake a navigation mesh from the collision geometry and let agents walk it. Recast/Detour is the usual open library (zlib licence).
- **Proposal:** NavigationComponent on a box: bakes walkable ground from terrain + Colliders with Recast (agent radius, height, slope from a Character controller), saved beside the scene. FollowComponent asks it for a way when there is one, else goes straight. Needs 'drivenBy'. For The Hollow a straight follow with step/slope handling is enough.
- **Read:** https://github.com/recastnavigation/recastnavigation, https://dev.epicgames.com/documentation/en-us/unreal-engine/navigation-system-in-unreal-engine, https://docs.unity3d.com/Packages/com.unity.ai.navigation@2.0/manual/index.html, https://docs.godotengine.org/en/stable/tutorials/navigation/navigation_introduction_3d.html

### Objectives / quest list (importance 2, small)

- **What is there:** No quest, objective or counter type (search: nothing).
- **Today:** The world shows it: as in The Hollow, a stone sinks and a light appears in the square for each light that is awake.
- **Others:** None of the three has quests built in; they are made with their scripting, save and UI systems (from general knowledge, no page checked).
- **Proposal:** No system of its own: ObjectiveComponent {text, done when fact ...} listed by a screen text. Falls out of facts + screen text.

### Head look-at and feet on slopes (IK) (importance 2, medium)

- **What is there:** No IK or look-at: search for IK, LookAt, bone constraint finds nothing. Pose math is there (sc/scene/animation/AnimationPose.h).
- **Today:** Turn the whole model by rotation keys. A steep ramp shows floating hooves: keep slopes gentle.
- **Others:** Godot: LookAtModifier3D and IK modifiers on the skeleton. Unity: Animation Rigging (aim and IK constraints). Unreal: control rigs.
- **Proposal:** HeadLookComponent beside the Animator {bone, share for its parents, target entity or nearest character/Trigger, farthest angle, speed}: small and gives animals life at once. FootPlacementComponent (two-bone IK, rays through ScenePhysics) after that. Both change the pose inside AnimationSystem::Update, before it makes the skin matrices (sc/scene/AnimationSystem.cpp), so that step has to be opened first.
- **Read:** https://docs.godotengine.org/en/stable/classes/class_lookatmodifier3d.html, https://docs.godotengine.org/en/stable/classes/class_skeletonmodifier3d.html, https://docs.unity3d.com/Packages/com.unity.animation.rigging@1.3/manual/index.html

### Triggers: whom exactly, leaving, how long, how many (importance 2, small)

- **What is there:** TriggerComponent has only 'characters' and 'things' (sc/physics/TriggerComponent.h:43-44); Movers and Keyframes see just 'somebody is in it'; a Signal of Animation states also fires when somebody comes in (sc/game/AnimationSources.cpp:106). The runtime list of who left is for C++ only.
- **Today:** Separate places; 'things' only with crates nobody else brings; Mover pingPong + stay for leaving.
- **Others:** Unity: OnTriggerEnter/Exit/Stay with tags and layers. Godot: Area3D signals. Unreal: Trigger Volumes begin/end overlap.
- **Proposal:** TriggerComponent: only (list of entities or a name begins with), afterSeconds, atLeast (number of them). Entered/left/emptied become conditions of 'When'.
- **Read:** https://docs.unity3d.com/ScriptReference/MonoBehaviour.OnTriggerEnter.html, https://docs.godotengine.org/en/stable/classes/class_area3d.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/trigger-volume-actors-in-unreal-engine

### Rigid bodies on an event: wait, wake, get a push; and Keyframes on them (importance 2, small)

- **What is there:** Bodies are awake from the first frame (sc/physics/PhysicsWorld.cpp:248); runtime.push is for C++ (RigidBodyComponent.h:14). RigidBodies::Falls excludes Movers and Rotators but not Keyframes (RigidBodies.cpp:38), so keys and physics would both write such an entity.
- **Today:** A rock rests on a plate that a Mover pulls away on the Trigger; what lies on it is woken by the moving plate. A Mover that shoves it.
- **Others:** Unity/Godot: sleeping, impulses from scripts. Unreal: simulate physics switched by Blueprint.
- **Proposal:** RigidBodyComponent: waitsFor (Trigger) and push at that moment. Until then it is fixed. Let Falls() exclude Keyframes with position/rotation tracks.
- **Read:** https://docs.godotengine.org/en/stable/classes/class_rigidbody3d.html

### Ropes, hinges, hanging things, cloth (importance 2, medium)

- **What is there:** docs/PHYSICS_PLAN.md:303-304: joints 'the next addition after phase 5', cloth left out. No Constraint in sc/physics; Jolt (vendored) has hinge, distance, path, soft bodies.
- **Today:** Looped rotation Keyframes about the hanging point (lanterns, signs); static rope models.
- **Others:** Unity: joints, Cloth. Godot: Joint3D, SoftBody3D. Unreal: physics constraints.
- **Proposal:** JointComponent {to: entity or the world, kind: hinge/ball/rope, limits, motor} on a Rigid body; a rope = a row of capsules made by a tool. Cloth last (soft bodies need a mesh that changes each frame).
- **Read:** https://docs.unity3d.com/Manual/Joints.html, https://docs.unity3d.com/Manual/class-Cloth.html, https://docs.godotengine.org/en/stable/classes/class_joint3d.html, https://docs.godotengine.org/en/stable/tutorials/physics/soft_body.html, https://jrouwe.github.io/JoltPhysics/index.html

### Birds, fish, butterflies in a flock (importance 2, small)

- **What is there:** No flocking (search flock/boid: nothing).
- **Today:** Particles with a flipbook of wing beats in a Box shape; or groups under Rotators at different speeds and heights, with vertical ping-pong Movers.
- **Others:** Godot documents thousands of fish as particles with a swim shader; Unity and Unreal have no such component (general knowledge).
- **Proposal:** FlockComponent {model, how many, room (box/ball), speed, together/apart, flees from characters within}: boids on the processor for some hundreds, drawn instanced like a Scatter, no entities. Wings by vertex motion (see wind).
- **Read:** https://docs.godotengine.org/en/stable/tutorials/performance/vertex_animation/controlling_thousands_of_fish.html

### Shadow limits and picture settings are not part of a scene or game (importance 2, small)

- **What is there:** Shadows for 1 directional and 8 local lights, sun shadows to 100 m (sc/renderer/Core/RenderTypes.h:216-219); changed only in the editor's Renderer panel (Editor/src/editor/RendererPanel.cpp:509). Game.exe starts from RenderEnvironment() and takes only anti-aliasing from game.json (Game/src/GameApp.cpp:37,127), so the built game may differ from the editor.
- **Today:** Give castsShadows to at most 8 local lights that can be near at once; the rest are lit without.
- **Others:** Unreal/Unity/Godot keep such limits in project or quality settings (general knowledge).
- **Proposal:** A 'picture' object in game.json written by Build Game: shadow distance, atlas, shadowed lights, shading quality. Later chosen in the settings menu.

### Pictures thrown by lights (cookies) (importance 1, small)

- **What is there:** LightComponent has no texture (sc/scene/Components.h LightComponent; LightGPU).
- **Today:** Real shadows: a spot light with shadows behind a leaf card or window grid (up to 8 such lights).
- **Others:** Unity: cookies. Godot: light_projector. Unreal: light functions.
- **Proposal:** LightComponent::picture for spot (and sun, tiled): one texture array, index in LightGPU, read in the light loop. Animated by scrolling = moving leaves' shade or water glitter.
- **Read:** https://docs.unity3d.com/Manual/Cookies.html, https://docs.godotengine.org/en/stable/classes/class_light3d.html, https://dev.epicgames.com/documentation/en-us/unreal-engine/using-light-functions-in-unreal-engine

### Other languages (importance 1, small)

- **What is there:** No string table; texts would be in pictures today.
- **Today:** One set of pictures per language and a copy of the scene.
- **Others:** Unity: Localization package. Godot: translations from CSV/PO. Unreal: text localisation (not checked).
- **Proposal:** Only with screen text: texts/<language>.csv, a ScreenText may name a key; the language is in game.json or Windows'. Same rule for sound files.
- **Read:** https://docs.unity3d.com/Packages/com.unity.localization@1.5/manual/index.html, https://docs.godotengine.org/en/stable/tutorials/i18n/internationalizing_games.html

### Things that break (importance 1, medium)

- **What is there:** No destructibles; Rigid bodies and up to 16 convex pieces exist (sc/physics/ConvexPieces.h), nothing swaps or breaks at run time.
- **Today:** Already broken pieces as Rigid bodies held by a plate that a Mover removes; the whole model hidden (mesh.visible) by the same Trigger under a dust burst. The whole model may have no Collider of its own (hiding does not switch it off), and the dust comes from an Animation event or an emitter a Mover brings in.
- **Others:** Unreal: Chaos Destruction. Unity/Godot: swap for pre-broken pieces (general knowledge).
- **Proposal:** BreaksComponent {prefab of pieces, by a push harder than, or on Trigger}: hides itself, places the prefab with its speed. Needs switching off/placing prefabs.
- **Read:** https://dev.epicgames.com/documentation/en-us/unreal-engine/destruction-overview

## Fighting

Written down for a game in the manner of Dark Souls, before any of it is built. All of them are meant as components of the engine that any game can use, not as code of one
game. Under "Others" is general knowledge; no pages were read for these.

### Health and damage (small)

- **What is there:** Nothing. No component has a number that something else can lower.
- **Today:** No way round it.
- **Others:** Unreal has damage events on every actor and leaves the health to the game. Unity and Godot leave both to the game.
- **Proposal:** HealthComponent {most, now, comes back per second, side} and DamageComponent beside a Trigger or a Collider {how much, how often, which sides}. What happens at 0 is not its business: it sets a
  Signal and a value of Animation states (hurt, dead), like the Character controller's own values do. Falling from high up is damage too. A bar for it needs pictures on the screen.

### Attacks (medium)

- **What is there:** Animation states can play a swing on a Signal, Animation events mark moments of a clip, root motion carries the step forward. No key starts an attack: the keys are fixed (sc/game/GameInput.cpp), and
  there is nothing on a bone to carry a weapon or to hit with.
- **Today:** No way round it.
- **Others:** Unreal: notify states on a montage that sweep the weapon between two frames. Unity: animation events that switch a collider on and off.
- **Proposal:** AnimationEventDoes::HitStart / HitEnd, and between them a shape hung on a bone is swept from its last place to its new one each step (PhysicsWorld), so a fast swing misses nothing; each one is hit once a swing.
  Needs: things on a bone, own keys, health.

### Stamina and dodge (small)

- **What is there:** Running and jumping cost nothing. A roll can be played with root motion once a key can start it.
- **Proposal:** StaminaComponent {most, comes back per second, waits before it does, costs of running, jumping, dodging, attacking}; the controller asks it first. The part of a clip that cannot be hit is a pair of Animation events.

### Lock-on (medium)

- **What is there:** A Spring arm follows its character and can come round behind it; CameraDirector blends between cameras. Neither looks at another entity, and the character looks where it walks or where the camera looks
  (CharacterFacing).
- **Proposal:** LockOnComponent on whoever can be aimed at {point, how far}, a key that takes the nearest to the middle of the picture and changes to the next one, a Spring arm that keeps both in the picture, and
  CharacterFacing::Target with side steps chosen by Animation states (the walking direction as a value).

### Enemies (large)

- **What is there:** Every Character controller gets the player's keys; there is no path finding.
- **Proposal:** Three parts that are useful alone: a source of input for each character (see "Characters that are not the player"), a sense {how far and how wide it sees, whether something is in the way}, and a behaviour in
  states (stand, walk a path, follow, attack, go back) that can be made like Animation states. A navigation mesh only when the places get complicated: on open ground and in simple halls walking straight and sliding along walls is enough to begin with.

### Resting place (small)

- **What is there:** Triggers and Scene doors.
- **Proposal:** The CheckpointComponent of "Save games and checkpoints" with two more switches: health back, and everything of a chosen side back where the scene has it.
