# DX11Engine

A Direct3D 11 engine in C++ with an ImGui scene editor. Windows only.

What is in it today:

* **Worlds:** sculpted and painted terrain with biomes, cliffs, rivers, lakes and seas, things scattered by rules, rocks, paths, prefabs.
* **Pictures:** clustered lights, shadows, a procedural sky with clouds, fog, reflection probes, glass and water, particles, automatic exposure, materials and node graphs.
* **Games:** characters, physics (Jolt), Triggers, doors between scenes, keyframes and cut-scenes, animation states, sound, menus and text, and a game's own C++ code. **Play** tries it in the
  editor, **File > Build Game** makes a folder that runs without it.
* **Models** through Assimp, with skeletons and animations; files can be moved and renamed without breaking a scene.

What it does not have yet is listed in [docs/ENGINE_GAPS.md](docs/ENGINE_GAPS.md): no gamepad, no saved games, no navigation for enemies, for example. How it is built, the rules the code follows and what is
next: [docs/ROADMAP.md](docs/ROADMAP.md).

## Build

Requirements: Windows, Visual Studio with an MSVC that supports C++23 (the "Desktop development with C++" workload), CMake 3.21
or newer (3.26+ recommended: the Editor's asset copy is then incremental), Git.

```bash
git clone https://github.com/flavian101/DX11Engine.git
cd DX11Engine
git submodule update --init --recursive    # ImGui follows the 'docking' branch of the fork (see .gitmodules)
cmake --preset vs2022                       # or vs2026 (CMake 4.2+), or ninja from a Developer PowerShell: see CMakePresets.json
cmake --build --preset vs2022-development --target Editor
```

There are three configurations (Visual Studio's drop-down, or the end of a build preset's name):

| Configuration | What it is | Use it for |
|---|---|---|
| **Development** | optimised like Release: the same frame rate, about a tenth slower at opening and saving; asserts and debug information are on | everyday work in the editor |
| **Debug** | nothing optimised, every check: checked iterators and heap, the D3D11 debug layer's messages. About ten times the processor time a frame, twenty times at opening and saving | hunting a bug, after a change to the renderer |
| **Release** | no asserts, no debug information | what a game ships (File > Build Game copies the `Game.exe` of the editor's own configuration), measuring |

Development can be debugged like Debug: with Visual Studio 2022 17.14 or newer it is built for C++ Dynamic Debugging. Set a breakpoint or step in, and
that function goes on in an unoptimised copy, with all its variables; the rest of the program stays fast. (The copy is `Editor.alt.exe`, beside
`Editor.exe`: it is for the debugger, do not start it. Third-party libraries and the tests have none.) Building takes longer for it: after a change to one file 22 s against 13 s in Debug.

Without presets: `cmake -S . -B build -A x64` picks the newest Visual Studio (add `-G "<generator>"` to choose), then
`cmake --build build --config Development --target Editor`. The Visual Studio solution is `build/vs2022/DX11Engine.sln` (or `build/DX11Engine.sln`).

You can also open the folder in Visual Studio ("Open a local folder") and let it configure CMake. After pulling a commit
that moves a submodule, run the `git submodule update` line again.

The repository has no Visual Studio project files: CMake generates them (`cmake -S . -B build -A x64` writes
`build/DX11Engine.sln`), so there is one build description to keep right.

**Engine and projects are separate.** The build copies the engine's own files, `DXEngine/assets/shaders` and `DXEngine/assets/content`
(a few MB: the terrain presets' textures), next to the executable. That folder is the **engine root**: the nearest folder that has
`assets/shaders`, looked for from the executable's folder upwards and then from the working directory upwards (`EngineRoot`).
A game's models, textures and scenes live in a **project**, any folder with a `.dxproject` file, outside this repository:

```
MyGame/  MyGame.dxproject   assets/{scenes,models,textures}   terrains/   .cache/ (cooked textures and models, thumbnails, logs)   .editor/ (layout, last scene)
```

The Editor opens the project named on its command line (`Editor.exe --project D:\Games\MyGame`), else the one it had open last,
else `Documents\DXEngine Projects\My Project` (made the first time). **File > New Project / Open Project / Recent Projects** switch
to another one (the editor restarts on it, asking about unsaved changes first). Scene files store names relative to the project, so
a project moves between machines as a whole; the engine's own files are named `engine:content/...` and are found wherever the engine
is. The sample models and textures are a project of their own, outside the repository: open it with File > Open Project, and set
`-DDXENGINE_SAMPLES_DIR=<its folder>` when configuring so the tests that load its models find them.

Files of a project may be moved and renamed, in the Content Browser or without the editor: a file that something names gets a small
`<file>.id` beside it, and what names it finds it by that. Put the `.id` files into version control with the files they belong to
(`.cache/` and `.editor/` stay out of it).

The Editor watches the shader files (and the files they `#include`) under the engine root and rebuilds what depends on a saved one
within about half a second; a compile error shows in the status bar, in the Console and in Renderer > Shaders, and the old version
keeps drawing until the file compiles. After a CMake build the engine root is the executable's folder, so edit the copy of a shader
there (a build copies the original, `DXEngine/assets/shaders`, over it again). A project starts with the scene you last opened or
saved in it (`.editor/editor_prefs.ini`); before there is one, or when it is gone, with the start scene its
`.dxproject` names; without that it builds a small demo scene.

### Code of a game's own

A game can have components and systems of its own, in C++. They live in its project, in a folder `code/`: any `.cpp` and `.h` files, with one function
`RegisterGameCode` in them (`DXEngine/src/game/GameCode.h` shows one; `tests/data/code_project` is a small project that has some). The build then makes
an editor and a game of the project's own, with that code in them.

From the editor, in **Tools > Code**:

* **Add code to this project** writes a first `code/GameCode.cpp`: a component *Hover* and the system that moves what has it. Change it into what the game needs.
* **Build code** (**Ctrl+B**) builds in the background; go on working meanwhile. The bar at the bottom shows how far it is and has a **Stop**. What the compiler finds is in the
  **Console**: a double click on it opens the file at that line, in Visual Studio when there is one.
* **Restart now**, offered after a build, asks about unsaved changes and opens the project again in its own editor. The undo history does not come along.

**When the game's code crashes**, the editor goes with it. What was not saved does not: **Play** first puts a copy of a scene with unsaved changes into the project's `.editor`
folder, and the next start offers to open it. Nothing of the project is changed by that until you save. An endless loop is the same: end the editor in the Task Manager and start it again.

Building needs the build folder the editor came from, the engine's source and the compiler. Where one of them is missing, the menu says which.

The same by hand: tell the build folder about the project once, then build it.

```bash
cmake -DDXENGINE_ADD_PROJECT=D:/Games/MyGame build/vs2022
cmake --build build/vs2022 --config Development --target MyGameEditor
```

(In a preset's `ninja` folder without `--config`.) They are called after the `.dxproject` file and lie in `build/vs2022/Projects/MyGame/Development`:
`Editor.exe` and, for File > Build Game, `Game.exe`. Open the project with any editor of that build and configuration, and its own one starts: **Add Component**, the
Inspector, the Timeline and **Play** know the game's own components and systems. The editor says so beside the project's name and in the Console (with the way to build it) when the code
is not built yet, or was changed since, and **Build Game** then builds nothing rather than a game with old code. A project without code opens in the engine's own editor. In Visual Studio they are the targets `MyGameEditor` and `MyGameGame`; make `MyGameEditor` the
startup project, and F5 debugs the game's code in the editor. (Under a debugger, or with `--stay` on its command line, an editor opens every project itself.) After a change, build again and start the new editor (the build does not mind that the old
one still runs: it is renamed). The engine itself is built once, for all projects; a project's two programs take about 30 MB in Release and 1 GB in
Development, nearly all of it debug information. To forget a project, take its folder out of `DXENGINE_PROJECTS` (`cmake -DDXENGINE_PROJECTS= build/vs2022`
forgets them all).

## Using the editor

* Hold the **middle mouse button** over the viewport to look around, **W A S D** to fly, the mouse wheel changes the speed.
* Left click picks, **Ctrl / Shift + click** adds to the selection (Ctrl also takes out; in the hierarchy Shift selects a range), a **left drag**
  in the viewport selects everything inside the box, **Ctrl+A** selects all. **F** frames the selection, **Q W E R** select / move / rotate / scale
  (the gizmo moves the whole selection as a group), **Ctrl+D** duplicates, **Del** deletes (both act on everything selected), **Ctrl+Z / Ctrl+Y** undo and redo (one step per finished edit: a drag is one step). **F1** plays and stops (play hides the panels and runs the game systems; stop puts the scene back exactly as it was). Physics is only there when a scene uses it: a thing is solid when it has a **Collider** (Inspector > Add Component, or **Tools > Colliders** for many at once), a terrain by its **Solid** switch, what a Scatter places by its item's **Collision** setting (its trunk, its hull, or exactly). **View > Collision** shows what is solid as lines, also while playing; **Edit shape** in the Inspector drags a box, sphere or capsule to size. A **Trigger** (right-click > Trigger) is an area that is not solid and notices who walks in and out; a **Mover** can wait for one (*Move when somebody comes near*), which makes a door. A **Rigid Body** falls, is pushed by the player and carried by lifts. **Shift+End** (Edit > Drop to rest) lets the selection fall and tumble while editing, and leaves it where it comes to rest: a pile of stones. It needs no Collider. **Renderer > Anti-aliasing** chooses how edges are smoothed (Temporal, FXAA or Off), in the editor and in the game it builds.
* **View > Timeline** gives anything keyframes: select it, **Add keyframes**, turn on **Record**, drag the ruler to another time and change something (its place, a
  light's brightness, how a material glows): that is a key. Drag keys to other times, right-click one for how it goes on from there, **Ctrl+C / Ctrl+V** copies them to
  the moment that is seen, **Del** deletes. Back at the start (**Home**) the scene is as it is saved, and moving the object moves all of its keys along. In the Inspector:
  whether it plays once, again and again or back and forth, and which Trigger it waits for. A **cut-scene**: a second camera (not Primary) with keys on **Camera: priority**, 0,
  then 2000, then 0. **Material: opacity** lets a thing fade away, **Particles: rate** starts and ends an effect.
* **Text, menus and fades:** `+` > **Screen** puts something over the picture: a text, a picture, a bar, a button, a pause menu, a title screen, the name of a place, a hint, a fade to black. It is
  seen in the viewport as the game will show it: click it, drag it, pull its edges. With a Trigger selected, the name, the hint and the fade wait for that one; otherwise they get their own, to be moved
  to its place. In the Inspector, **Screen Rect** says where it is and when it is seen. A menu shows while it, or something in it, is selected. **Show > Screen** hides all of it while you build.
* **Sound:** drop a `.wav`, `.mp3`, `.flac` or `.ogg` file into the viewport and it is heard from there; the circles show how far. Or `+` > **Sound**: music, ambience, a sound when somebody walks in, footsteps (an Animation
  Event asks for them), the echo of a place. Double click a file in the Content Browser to listen to it. A scene is heard in **Play** and in the game; the loudspeaker beside Play mutes the editor. **View > Sound volumes** says how
  loud effects, ambience, voices, music and menus are in the game.
* **Who collides with whom:** **View > Physics layers** has a tick for every two layers. Add one there ("Barrier"), take its tick with *Things* away, and choose it as *Layer* in the Inspector of
  a wall's Collider: the player is stopped, a barrel rolls through. A Trigger's *Only* makes it notice some layers alone. Characters pass each other until
  *Characters* and *Characters* are ticked. It counts from the next Play.
* **When something is struck:** **Contact Events** (Inspector > Add Component > Physics) on a barrel, a floor or a character: a thud, dust, a signal, keyframes. **Give it a sound** makes the Sound; choose its file.
  *From* is how fast it has to be hit, *Full at* from where on it is as loud as it goes, and dust comes off where it was struck. While it plays the section says how hard the last blow was.
* **Animations on keys:** select a character and open **View > Animation**. **Set up from its animations** makes standing, walking, running and jumping. For an attack, a wave, a block: **Play one on a key** (at the
  right when nothing is chosen, or a right click on the sheet), *once, when it is pressed* or *as long as it is held*, and choose the animation. That gives it a key, a value that waits for the key, a state and the ways
  there and back, all of which can be changed: the key in the opened value at the left. Press **Play** and try it.
* **Input Actions** (Inspector > Add Component, on a character): what the player can do, by name, and the keys and mouse buttons that do it. *Forward, Back, Left, Right, Run, Jump* and *Crouch* are always there and can have
  other keys here; add your own beside them. The Character Controller and the Animation window both use them.
* **Character Controller:** the body that bumps into things is part of it (an upright capsule, blue lines while it is selected), so a character needs no Collider. **Fit the body to the model** makes it as high and as wide as the
  model. **Driven by** *Nobody* is for somebody who is not the player.
* **Animation Events** (Inspector > Add Component, on something with an Animator; also in **View > Animation** for a state's clips): something that happens at a
  moment of an animation. **Find the footsteps** puts one wherever a foot comes down; or drag along the strip until the model is seen where you want it and double
  click there; the list below has them all, also two that lie on each other. Each can give off particles (**Give it dust** makes an emitter for it), fire a signal of the Animation states or play keyframes. **Root Motion** lets an
  animation that goes somewhere (a lunge, a roll) take its character along while the game runs; animations made in place are not changed by it.
* The **Content Browser** (bottom of the window) shows everything in the `assets` folder as tiles with pictures: models, textures, skyboxes
  (a single HDRI, or a folder of six cube-map faces, which counts as one skybox), scenes and other files. Folders on the left and as
  breadcrumbs, filter chips, search, tile size (Ctrl + wheel), a list view, and a details pane. **Double click** a model to add it to the
  scene (or drag it onto the viewport), a cube-map skybox to make it the sky, a scene to open it. A model that is new to the project is read in the
  background: go on working, it appears where you were looking when you asked for it (**Ctrl+Z** takes it back while it loads). Pictures of textures are made in the
  background; a model's picture is drawn by the renderer once it is imported (**Options > Generate model previews** does it for all of
  them). Pictures are kept in `.cache/thumbnails`, which is safe to delete.
  **Rename, move and delete files there, not in the Explorer:** F2, Del, or drag a file or a folder onto another folder. Every scene and prefab that
  uses it is updated with it (**Take back** in a folder's menu undoes the last one). Deleting says first who uses the file, and goes to the Recycle Bin.
  **Several at once:** Ctrl or Shift + click, **Ctrl + A**, or draw a box from an empty place; then drag, move, delete or add them to the scene together
  (models and prefabs come in side by side). The **star** on a tile makes a file or folder a favourite; **Favourites** and **Recent** on the left list
  them, and the asset fields show them first. The browser opens the way you left it (`.editor/content_browser.json`).
  **From outside:** **Import** takes several files at once, and files or whole folders can be dragged in from the Explorer: onto the viewport they also
  come into the scene. Parts of one building or level go where they belong in it, other models side by side (or say which in the menu).
  **From Blender to a level,** step by step: `docs/BLENDER_TO_ENGINE.md`.
* The **Hierarchy**: the arrow keys walk through it, **F** goes to what is selected, **Ctrl+G** puts it into a folder, `t:light` (or `t:collision` ...) in the
  search box shows one kind, and each thing found says where it is.
* A **prefab** is something built once and placed many times. Right click an object in the Hierarchy > **Make prefab...**, then double click
  its file in the Content Browser (or drag it onto the viewport) for each copy. Change any copy, and **Update prefab** in the Inspector gives
  the change to all of them; without it the change stays that copy's own, and **Revert** drops it.
* A **material** is edited in the Inspector: **Shading** chooses between Lit, Emissive and Unlit, **Glows** makes a lit one glow as well, and one
  image that holds occlusion, roughness and metallic (ORM, RMA, a Unity mask map) goes into its row under Textures, with its channel order below.
  **Make a material file** turns it into a `.dxmat` that many objects can share: a change is seen on all of them. The Content Browser's **Material**
  button makes a new one, a right click on a texture makes one of the whole set, and a tile dragged onto an object puts it there.
* A **material graph** adds an effect that settings cannot do: a glow that moves, a blend of two looks, a dissolve. In the Inspector, under a
  material's **Graph**, **New graph** offers those three to begin with, and **Open the graph** shows its nodes (View > Material graph). A right click
  on the sheet adds a node, a drag from pin to pin joins two, and a wire let go over nothing asks for the node at its end. A Number or a Colour
  that has a name shows up in the Inspector of every material that uses the graph, and each material can set its own value.
* **File > Save / Open / New** (Ctrl+S / Ctrl+O / Ctrl+N, Ctrl+Shift+S for Save As) write and read the scene as a `.dxscene` text file. It stores
  names for meshes, models and textures, not the assets themselves, so keep the files it names where they were. Problems found while loading
  are listed in the Console.
* The **Console** (a tab beside the Content Browser, View > Console) shows what the engine says: errors, warnings and what happened
  (an import, a scene opened, a shader reloaded), filtered by level, category and text. **Verbose** adds the engine's detail for
  debugging it (each mesh imported, each shader variant built). Everything, verbose included, also goes to the debugger's output and to
  `.cache/logs/Editor.log` in the project (`Game.log` in the game's folder): neither opens a console window.
* **View > View 2** shows the scene through a second camera in its own window (it starts at the editor camera's pose;
  "Pin to editor camera" copies the pose again).

## Tests

Most of the engine's logic is tested without a GPU or a window:

```bash
cmake --preset vs2022                              # the presets switch the tests on (-DDXENGINE_BUILD_TESTS=ON without presets)
cmake --build --preset vs2022-debug --target dx_tests      # Debug is what the two lines below run
ctest --preset vs2022-unit                         # the tests that need no GPU; vs2022-gpu runs the ones that need a D3D11 device
```

One test is one file in `tests/` and one executable named after it (`scene_tests`); build just that one with `--target scene_tests`.
Tests are labelled `unit` or `gpu` (`ctest -L unit`). Adding a test is one `dx_add_test(...)` line in `tests/CMakeLists.txt`.

GitHub builds every push and every pull request from nothing, and runs the `unit` tests (the *Actions* tab; `.github/workflows/build.yml`). The same here, in a folder of its own (`build/ci`):

```bash
powershell -ExecutionPolicy Bypass -File tools/build_and_test.ps1
```

Its machines have no graphics card: run the `gpu` tests yourself after a change to the renderer, a shader or the importer.

## Layout

| Path | What |
|---|---|
| `DXEngine/src/app`, `input`, `events` | the application loop, layers, input and event types |
| `DXEngine/src/platform/windows` | everything Win32: the window, the input backend, the resource script (icon) |
| `DXEngine/src/RHI` | graphics device interface and the D3D11 backend |
| `DXEngine/src/renderer` | frame context, render graph, passes, systems (extraction, lights, shadows), shader and resource caches |
| `DXEngine/src/scene` | scene, entities, components, transform and animation systems, the picking ray |
| `DXEngine/src/resources` | what the renderer draws with: meshes, materials, textures and image loading, shader programs |
| `DXEngine/src/assets` | files and their names, the asset catalog, the engine root (`EngineRoot`), model import (`assets/model`) |
| `DXEngine/src/project` | a project's files as a whole: `Project`, importing and moving files, finding what a scene names |
| `DXEngine/src/serialization` | the JSON model the scene files are written with |
| `DXEngine/assets` | engine files every application needs: the HLSL (`shaders/`) and the icon |
| `Editor/src/editor` | editor panels, GPU-free editor logic and the ImGui layer: the `DXEngineEditor` library (the engine, `DXEngineCore`, does not link ImGui) |
| `Editor` | the editor application (the sample models and textures are a project outside the repository) |
| `Game` | the player: runs a scene made in the editor (`game.json` says which), no UI, links `DXEngineCore` only (CMake only) |
| `samples/Forest` | a small project to open in the editor (hills, pines, a sky, a player); `Game.exe` plays it when it is run from the build |
| `DXEngine/src/game`, `physics`, `audio`, `ui` | what runs in a game, what is solid and falls, sounds, what a game has on its screen |
| `tests` | tests, in folders that mirror the source tree (`tests/scene`, `tests/renderer`, ...) |
| `tools` | the build and test run that GitHub does (`build_and_test.ps1`), the git hook |
| `cmake` | CMake modules: third-party libraries, helper functions, the programs of projects with code (`ProjectCode.cmake`) |

The folders of `DXEngine/src` have an order: each includes only the ones below it (`docs/ROADMAP.md`, "The order of the modules"; `module_order_tests` checks it).

## Contributing

After cloning, run once: `git config core.hooksPath tools/hooks`. The pre-commit hook refuses new or changed files above
10 MiB: every version of it would stay in the history (see C6 in the roadmap).

Fork, branch, keep commits small and focused, and say what you tested. Read [docs/ROADMAP.md](docs/ROADMAP.md) first: it
holds the rules the code follows and the list of known problems. If a change makes that file untrue, update it in the
same commit.

## License

See [LICENSE.txt](LICENSE.txt).
