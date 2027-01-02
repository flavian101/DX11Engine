# Code of a game's own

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
