<p align="center">
  <img src="DXEngine/assets/icon/icon.png" alt="The Somnium Engine logo: a crescent moon around mountains, waves and a star" width="180">
</p>

<h1 align="center">Somnium Engine</h1>

<p align="center">
  A Direct3D 11 game engine in C++23, with an editor for building worlds and playing them.
</p>

<p align="center">
  <a href="https://github.com/flavian101/SomniumEngine/actions/workflows/build.yml"><img src="https://github.com/flavian101/SomniumEngine/actions/workflows/build.yml/badge.svg?branch=master" alt="Build and test"></a>
  <img src="https://img.shields.io/badge/platform-Windows-5b2a86" alt="Platform: Windows">
  <img src="https://img.shields.io/badge/C%2B%2B-23-5b2a86" alt="C++23">
  <img src="https://img.shields.io/badge/renderer-Direct3D%2011-5b2a86" alt="Renderer: Direct3D 11">
</p>

<p align="center">
  <img src="docs/images/editor.png" alt="The Somnium Engine editor with the Forest sample open: pines on green hills under a cloudy sky">
</p>

Shape a landscape, place things in it, give them light, sound and movement, and press **Play**. **File > Build Game** then makes a folder that runs without
the editor. Somnium Engine was called DX11Engine before.

**Contents:** [What it can do](#what-it-can-do) · [Getting started](#getting-started) · [A game of your own](#a-game-of-your-own) ·
[Documentation](#documentation) · [Tests](#tests) · [Source tree](#source-tree) · [Contributing](#contributing) · [License](#license)

## What it can do

| | |
|---|---|
| **Worlds** | sculpted and painted terrain with biomes, cliffs, rivers, lakes and seas; plants and stones scattered by rules; rocks, paths and prefabs |
| **Rendering** | clustered lights, shadows, a procedural sky with clouds, fog, reflection probes, glass and water, particles, automatic exposure, temporal anti-aliasing or FXAA |
| **Materials** | physically based materials shared between objects, and a node graph for the effects that settings cannot do |
| **Animation** | skeletons, animation states, events and root motion; keyframes and cut-scenes on a timeline |
| **Gameplay** | characters, physics (Jolt), triggers, doors between scenes, input actions, menus and text on the screen, and game code in C++ |
| **Sound** | sounds in a place, music, ambience, footsteps and echoes |
| **Editor** | undo for every edit, a content browser that keeps references right when files move, model import through Assimp, shaders that reload when they are saved |

What is still missing is written down too, in [docs/ENGINE_GAPS.md](docs/ENGINE_GAPS.md): among other things there is no gamepad support, no saved games and no navigation for
enemies yet.

## Getting started

You need Windows, [Git](https://git-scm.com), [CMake](https://cmake.org) 3.21 or newer, and Visual Studio 2022 or 2026 with the **Desktop development with C++** workload.

```bash
git clone https://github.com/flavian101/SomniumEngine.git
cd SomniumEngine
git submodule update --init --recursive
cmake --preset vs2022
cmake --build --preset vs2022-development --target Editor
```

For Visual Studio 2026 (CMake 4.2 or newer) write `vs2026` in place of `vs2022`. Then open the sample that comes with the engine, a small forest:

```bash
build/vs2022/Editor/Development/Editor.exe --project samples/Forest
```

| Key | What it does |
|---|---|
| **Middle mouse button**, **W A S D**, wheel | look around, fly, change the speed |
| **Left click**, **Ctrl / Shift + click** | select, add to the selection |
| **Q W E R** | select, move, rotate, scale |
| **F** | go to what is selected |
| **Ctrl+D**, **Del** | duplicate, delete |
| **Ctrl+Z**, **Ctrl+Y** | undo, redo |
| **F1** | play and stop |

Everything else is in the [editor guide](docs/EDITOR_GUIDE.md); the three configurations (Development, Debug, Release) and building without presets are in
[docs/BUILDING.md](docs/BUILDING.md).

## A game of your own

A game is a **project**: a folder of its own, outside this repository, that **File > New Project** makes.

```
MyGame/
  MyGame.dxproject      its name and the scene it starts with
  assets/               scenes, models, textures
  terrains/             the landscapes
  code/                 C++ of the game's own, if it has any
```

### Code of a game's own

Components and systems in C++ go into the project's `code/` folder. **Tools > Code > Add code to this project** writes a first one to change, and **Ctrl+B** builds it in the
background while you go on working. By hand it takes two lines:

```bash
cmake -DDXENGINE_ADD_PROJECT=D:/Games/MyGame build/vs2022
cmake --build build/vs2022 --config Development --target MyGameEditor
```

More about it, and what happens when that code crashes: [docs/GAME_CODE.md](docs/GAME_CODE.md).

## Documentation

| Document | What is in it |
|---|---|
| [Editor guide](docs/EDITOR_GUIDE.md) | every part of the editor and how to use it |
| [Building](docs/BUILDING.md) | configurations, Visual Studio, how projects and the engine's files are found |
| [Code of a game's own](docs/GAME_CODE.md) | components and systems in C++ |
| [Building a level](docs/LEVEL_GUIDE.md) | a whole level, step by step, for somebody who has never made one |
| [From Blender to the engine](docs/BLENDER_TO_ENGINE.md) | exporting models and putting them into a level |
| [Lighting](docs/LIGHTING.md) | how light works here and how to set it |
| [Roadmap](docs/ROADMAP.md) | how the engine is built, the rules its code follows, known problems and what comes next |
| [Engine gaps](docs/ENGINE_GAPS.md) | what the engine does not have yet |

## Tests

Most of the engine's logic is tested without a graphics card or a window:

```bash
cmake --preset vs2022
cmake --build --preset vs2022-debug --target dx_tests
ctest --preset vs2022-unit
```

`ctest --preset vs2022-gpu` runs the tests that need a Direct3D 11 device: do that after a change to the renderer, a shader or the importer. One test is one file in `tests/`
and one program named after it, so `--target scene_tests` builds just that one; a new one is one `dx_add_test(...)` line in `tests/CMakeLists.txt`.

GitHub builds every push and every pull request from nothing and runs the tests that need no graphics card. The same on your computer, in a folder of its own (`build/ci`):

```bash
powershell -ExecutionPolicy Bypass -File tools/build_and_test.ps1
```

## Source tree

The code keeps the short name it always had, `DXEngine`, in its folders, its namespace and its file types (`.dxproject`, `.dxscene`), so projects made before the new name still open.

| Path | What is in it |
|---|---|
| `DXEngine/src` | the engine, one library without any user interface of the editor |
| `DXEngine/src/renderer`, `RHI`, `resources` | the render graph and its passes, the graphics device and its D3D11 backend, meshes, materials and textures |
| `DXEngine/src/scene`, `particles` | entities, components, terrain, animation, particles |
| `DXEngine/src/game`, `physics`, `audio`, `ui` | what runs in a game: its systems, collisions, sounds, what is on its screen |
| `DXEngine/src/assets`, `project`, `serialization` | files and their names, model import, projects, the format of scene files |
| `DXEngine/src/app`, `platform`, `input`, `events`, `core` | the application loop, Windows, input and the basics |
| `DXEngine/assets` | the engine's own files: shaders, terrain textures, the logo |
| `Editor` | the editor: its panels and tools, and the program |
| `Game` | the player, which runs a game without the editor |
| `samples/Forest` | a small project to open and play |
| `tests` | the tests, in folders that mirror the source tree |
| `cmake`, `tools` | build modules, the script GitHub runs, the git hook |

Each folder of `DXEngine/src` includes only the ones below it in a fixed order ([docs/ROADMAP.md](docs/ROADMAP.md), "The order of the modules"), and a test checks it.

## Contributing

1. Read [docs/ROADMAP.md](docs/ROADMAP.md): the rules the code follows and the list of known problems. If your change makes that file untrue, update it in the same commit.
2. Run `git config core.hooksPath tools/hooks` once after cloning. The hook refuses files above 10 MiB, which would stay in the history for good.
3. Work happens on the `development` branch; `master` has what is finished and tested. Branch from `development` and send pull requests there.
4. Keep commits small, and say what you tested.

## License

Somnium Engine is released under the [MIT License](LICENSE.txt), copyright (c) 2023-2027 Flavian Mwaura.

It stands on [Assimp](https://github.com/assimp/assimp), [Dear ImGui](https://github.com/ocornut/imgui), [DirectXTex](https://github.com/microsoft/DirectXTex),
[EnTT](https://github.com/skypjack/entt), [ImGuizmo](https://github.com/CedricGuillemet/ImGuizmo), [Jolt Physics](https://github.com/jrouwe/JoltPhysics),
[meshoptimizer](https://github.com/zeux/meshoptimizer), [miniaudio](https://github.com/mackron/miniaudio), [stb](https://github.com/nothings/stb) and
[TinyEXR](https://github.com/syoyo/tinyexr), each under its own license.
