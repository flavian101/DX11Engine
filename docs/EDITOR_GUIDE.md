# Using the Somnium Engine editor

* The **menu is in the title bar**. Drag the window by any free place of the bar, double click there to maximise it, right click for Windows' own menu; holding the mouse over the maximise
  button offers Windows' layouts. While playing the game has the whole window: move the mouse to its very top and the bar comes (**Esc** first, when the game holds the mouse).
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
