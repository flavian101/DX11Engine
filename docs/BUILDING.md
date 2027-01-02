# Building Somnium Engine

Requirements: Windows, Visual Studio with an MSVC that supports C++23 (the "Desktop development with C++" workload), CMake 3.21
or newer (3.26+ recommended: the Editor's asset copy is then incremental), Git.

```bash
git clone https://github.com/flavian101/SomniumEngine.git
cd SomniumEngine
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
`cmake --build build --config Development --target Editor`. The Visual Studio solution is `build/vs2022/SomniumEngine.sln` (or `build/SomniumEngine.sln`).

You can also open the folder in Visual Studio ("Open a local folder") and let it configure CMake. After pulling a commit
that moves a submodule, run the `git submodule update` line again.

The repository has no Visual Studio project files: CMake generates them (`cmake -S . -B build -A x64` writes
`build/SomniumEngine.sln`), so there is one build description to keep right.

## Projects

**Engine and projects are separate.** The build copies the engine's own files, `DXEngine/assets/shaders` and `DXEngine/assets/content`
(a few MB: the terrain presets' textures), next to the executable. That folder is the **engine root**: the nearest folder that has
`assets/shaders`, looked for from the executable's folder upwards and then from the working directory upwards (`EngineRoot`).
A game's models, textures and scenes live in a **project**, any folder with a `.dxproject` file, outside this repository:

```
MyGame/  MyGame.dxproject   assets/{scenes,models,textures}   terrains/   .cache/ (cooked textures and models, thumbnails, logs)   .editor/ (layout, last scene)
```

The Editor opens the project named on its command line (`Editor.exe --project D:\Games\MyGame`), else the one it had open last,
else `Documents\Somnium Engine Projects\My Project` (made the first time). **File > New Project / Open Project / Recent Projects** switch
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

A project can have C++ code of its own: [GAME_CODE.md](GAME_CODE.md).
