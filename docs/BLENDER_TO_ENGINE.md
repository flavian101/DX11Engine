# From Blender to a level in the engine

The one rule: **a level is arranged once, in Blender. In the engine its files are only added, never lined up by hand.**

Every file exported from the same .blend measures its positions from the same point, Blender's world origin (0, 0, 0). As long as every file of the
level stands at the same place in the engine, everything fits: walls, rooms, lamps, fires. When one of them stands 13 m further to the side, everything in
it is 13 m off. Nothing is wrong with the file then.

## Two kinds of models

| | A level or a building | A thing you place |
|---|---|---|
| Examples | temple, street, cave, its lights, its fires | chair, tree, barrel, lantern, character |
| Arranged in | Blender | the engine |
| Origin in Blender | leave everything where it is; the origin is the same for all files | at its feet, in the middle; the object stands on 0, 0, 0 |
| In the engine | add it, do not move it | drag it where you want it, copy it, make a prefab of it |

The editor tells them apart when a model is added: something that is 50 m across or more, that does not stand on its own origin, or that has only
lights and effects in it is a piece of a level. It goes to 0, 0, 0, or to the model it belongs to by its name (`temple_v5_fx` to `temple_v5_LOD0`),
also when that one was moved or turned. Everything else appears ahead of the camera. The message at the bottom says which it was.

## 1. In Blender

1. Work in metres (Scene > Units), and build around the world origin: the middle of the floor at 0, 0, 0.
2. Apply rotation and scale of the objects (Ctrl+A > Rotation & Scale).
3. Names do work for you:
   * `COL_Wall` is solid and not seen (a simple shape instead of the detailed wall), `Statue_LOD0`, `Statue_LOD1`... are levels of detail of one object.
   * a custom property `particles` on an empty makes it a fire, smoke or sparks in the engine.
4. Decide how many files (next section). One file per room or area: a collection each, export it with *Include > Active Collection*.
   **Do not move the room to the origin first.**
5. File > Export > glTF 2.0 with: Transform > **+Y Up** on; Data > Mesh > **Apply Modifiers** on; Include > **Punctual Lights** on;
   Include > **Custom Properties** on. No compression (Draco).

## 2. One file or parts?

| | One file | Parts (rooms, areas) |
|---|---|---|
| Good for | a first look, a single house, up to about 1 million triangles | a level you go on working on |
| A change | everything is exported and imported again | only that room |
| In the Hierarchy | one long list | a folder per room, hidden or shown with one click |
| Lights, collision, fires | easily end up in other files | in the file of their room |

Use the **light version for games**. A file called LOD0 with millions of triangles is for pictures.

## 3. In the engine

1. Content Browser: make a folder for the level (`models/temple`). **Import**, choose all files of the level together (Ctrl+A in the dialog), or drag the
   whole folder in from the Explorer.
2. File > New Scene. In the Hierarchy delete **Terrain**, if your level has its own ground.
3. Content Browser: open the folder, press **Models** above the files, click one file, **Ctrl+A**, right click > **Add to scene**. They come in fitted together,
   all at 0, 0, 0, as one step (Ctrl+Z takes all of them out).
4. With all of them still selected: right click one in the Hierarchy > **Put into a folder** (Ctrl+G), type a name. Move the whole level by this folder if you ever have to, never a part of it.
5. **Environment** window > Dawn, Noon, Dusk or **Night**. It drives the scene's own Sun Light and Moon Light.
6. **Create** menu > **Player (walks, with a camera)**. It appears ahead of the camera, perhaps in the air: put it on a floor with Position in the Inspector.
7. View > **Collision** shows what is solid. **F1** plays. **Ctrl+S** saves.

## 4. Afterwards

* **Changed something in Blender?** Export under the same name over the old file, then right click it > **Reimport**. New shapes and materials are in the
  scene at once. When objects were *moved, added or removed*, also delete that one part in the Hierarchy and add it to the scene again: it goes back to its
  place by itself. (That is why parts are quicker than one big file.)
* **Something is displaced?** Select it and the model it belongs to, right click *that* model in the Hierarchy > **Put where 'temple' is**. Or type 0, 0, 0
  for both in the Inspector (Position). Do not push it into place by eye.
* **Furniture you want to move in the engine** is not part of the level's file: export the chair by itself, standing on the origin.
* **Do not put the whole model and its parts into one scene:** everything would be there twice, and flicker.
