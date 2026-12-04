# DX11Engine

A Direct3D 11 engine in C++ with an ImGui scene editor. Windows only.

What is in it today: an EnTT scene with a transform hierarchy, clustered forward lighting (thousands of point and spot
lights), cascaded / spot / point shadows in one atlas, a material system with PBR-style shading and a linear colour
workflow, model import through Assimp (including skeletal animation), and an editor with hierarchy, inspector, viewport,
transform gizmo and renderer panels.

What it is not yet: a finished game runtime. Scenes can be saved and loaded, but the starting scene is still built in C++; Play
runs gameplay systems (`GameRuntime`) and Stop puts the scene back; scenes are drawn as linear HDR light and tone mapped (ACES Filmic by default), and lit from an environment (a procedural sky or an HDR image, baked on the CPU). [docs/ROADMAP.md](docs/ROADMAP.md) lists what is wrong and what comes next.

## Build

Requirements: Windows, Visual Studio with an MSVC that supports C++23 (the "Desktop development with C++" workload), CMake 3.21
or newer (3.26+ recommended: the Editor's asset copy is then incremental), Git.

```bash
git clone https://github.com/flavian101/DX11Engine.git
cd DX11Engine
git submodule update --init --recursive    # ImGui follows the 'docking' branch of the fork (see .gitmodules)
cmake --preset vs2022                       # or vs2026 (CMake 4.2+), or ninja from a Developer PowerShell: see CMakePresets.json
cmake --build --preset vs2022-release --target Editor
```

Without presets: `cmake -S . -B build -A x64` picks the newest Visual Studio (add `-G "<generator>"` to choose), then
`cmake --build build --config Release --target Editor`. The Visual Studio solution is `build/vs2022/DX11Engine.sln` (or `build/DX11Engine.sln`).

You can also open the folder in Visual Studio ("Open a local folder") and let it configure CMake. After pulling a commit
that moves a submodule, run the `git submodule update` line again.

The repository has no Visual Studio project files: CMake generates them (`cmake -S . -B build -A x64` writes
`build/DX11Engine.sln`), so there is one build description to keep right.

The Editor's build copies `Editor/assets` (sample models and textures) and `DXEngine/assets/shaders` next to the executable. Assets and
shaders are found under the **project root**: the nearest folder that has `assets/shaders`, looked for from the executable's
folder upwards and then from the working directory upwards (`ProjectRoot`). The application makes it the working directory
when it starts, so the Editor and the Game start the same way from Visual Studio, a shortcut or a terminal. The Editor watches the shader
files (and the files they `#include`) under the root and rebuilds what depends on a saved one within about half a second; a compile
error shows in the status bar and in Renderer > Shaders, and the old version keeps drawing until the file compiles. After a CMake build
the root is the executable's folder, so edit the copy of a shader there (a build copies the original, `DXEngine/assets/shaders`, over it again). Scene files are stored relative to the root; save yours
under `assets/scenes/` of the folder the Editor runs from (next to the executable after a CMake build; the copy step never
deletes, but a clean build folder starts without them).
The Editor starts with the scene file you last opened or saved (`last_scene` in `editor_prefs.ini`); before there is one, or
when it is gone, it builds a small demo scene.

## Using the editor

* Hold the **middle mouse button** over the viewport to look around, **W A S D** to fly, the mouse wheel changes the speed.
* Left click picks, **Ctrl / Shift + click** adds to the selection (Ctrl also takes out; in the hierarchy Shift selects a range), a **left drag**
  in the viewport selects everything inside the box, **Ctrl+A** selects all. **F** frames the selection, **Q W E R** select / move / rotate / scale
  (the gizmo moves the whole selection as a group), **Ctrl+D** duplicates, **Del** deletes (both act on everything selected), **Ctrl+Z / Ctrl+Y** undo and redo (one step per finished edit: a drag is one step). **F1** plays and stops (play hides the panels and runs the game systems; stop puts the scene back exactly as it was).
* The **Content Browser** (bottom of the window) shows everything in the `assets` folder as tiles with pictures: models, textures, skyboxes
  (a single HDRI, or a folder of six cube-map faces, which counts as one skybox), scenes and other files. Folders on the left and as
  breadcrumbs, filter chips, search, tile size (Ctrl + wheel), a list view, and a details pane. **Double click** a model to add it to the
  scene (or drag it onto the viewport), a cube-map skybox to make it the sky, a scene to open it. Pictures of textures are made in the
  background; a model's picture is drawn by the renderer once it is imported (**Options > Generate model previews** does it for all of
  them). Pictures are kept in `.cache/thumbnails`, which is safe to delete.
* **File > Save / Open / New** (Ctrl+S / Ctrl+O / Ctrl+N, Ctrl+Shift+S for Save As) write and read the scene as a `.dxscene` text file. It stores
  names for meshes, models and textures, not the assets themselves, so keep the files it names where they were. Problems found while loading
  are listed in the Content Browser's log (click the status line at its bottom).
* **View > View 2** shows the scene through a second camera in its own window (it starts at the editor camera's pose;
  "Pin to editor camera" copies the pose again).

## Tests

Most of the engine's logic is tested without a GPU or a window:

```bash
cmake --preset vs2022                              # the presets switch the tests on (-DDXENGINE_BUILD_TESTS=ON without presets)
cmake --build --preset vs2022-release --target dx_tests
ctest --preset vs2022-unit                         # the tests that need no GPU; vs2022-gpu runs the ones that need a D3D11 device
```

One test is one file in `tests/` and one executable named after it (`scene_tests`); build just that one with `--target scene_tests`.
Tests are labelled `unit` or `gpu` (`ctest -L unit`). Adding a test is one `dx_add_test(...)` line in `tests/CMakeLists.txt`.

## Layout

| Path | What |
|---|---|
| `DXEngine/src/app`, `input`, `events` | the application loop, layers, input and event types |
| `DXEngine/src/platform/windows` | everything Win32: the window, the input backend, the resource script (icon) |
| `DXEngine/src/RHI` | graphics device interface and the D3D11 backend |
| `DXEngine/src/renderer` | frame context, render graph, passes, systems (extraction, lights, shadows), shader and resource caches |
| `DXEngine/src/scene` | scene, entities, components, transform and animation systems, the picking ray |
| `DXEngine/src/resources` | what the renderer draws with: meshes, materials, textures and image loading, shader programs |
| `DXEngine/src/assets` | the asset catalog, the project root, model import (`assets/model`) |
| `DXEngine/src/serialization` | the JSON model the scene files are written with |
| `DXEngine/assets` | engine files every application needs: the HLSL (`shaders/`) and the icon |
| `Editor/src/editor` | editor panels, GPU-free editor logic and the ImGui layer: the `DXEngineEditor` library (the engine, `DXEngineCore`, does not link ImGui) |
| `Editor` | the editor application and its sample assets (`Editor/assets`: models, textures) |
| `Game` | the smallest application on the engine: a generated forest (terrain + trees) to fly through, no UI, links `DXEngineCore` only (CMake only) |
| `tests` | tests, in folders that mirror the source tree (`tests/scene`, `tests/renderer`, ...) |
| `cmake` | CMake modules: third-party libraries and helper functions |

## Contributing

After cloning, run once: `git config core.hooksPath tools/hooks`. The pre-commit hook refuses new or changed files above
10 MiB (the repository already carries ~450 MB of sample assets and every blob stays in the history; see C6 in the roadmap).

Fork, branch, keep commits small and focused, and say what you tested. Read [docs/ROADMAP.md](docs/ROADMAP.md) first: it
holds the rules the code follows and the list of known problems. If a change makes that file untrue, update it in the
same commit.

## License

See [LICENSE.txt](LICENSE.txt).
