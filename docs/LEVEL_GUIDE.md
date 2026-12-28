# How to build a level like The Forsaken Monastery

A guide for somebody who has never made a game level. It uses a real example you can open: the scene `the_forsaken_monastery` in the ark project,
built from a map drawn by an AI. What the engine cannot do yet for such a level is in [LEVEL_GAPS.md](LEVEL_GAPS.md).

## The short answers

**Do I need Blender?** Not for the ground. For the buildings you need *models*, and there are two ways to get them:

| What | Where it is made | Blender? |
|---|---|---|
| Hills, terraces, cliffs, a gorge | Landscape mode in this editor | No |
| Loose rocks | Rock mode in this editor | No |
| River, waterfall, lake | "Create" > water in this editor. A river digs its own bed | No |
| Trees, grass, stones by the thousand | A Scatter | No, but you need the tree model |
| Walls, arches, stairs, bridge, tower | A **kit** of models | Yes, *or* download a ready kit |
| Overhangs, caves, rock arches | Rock models | Yes, or download |

If you are starting out, **download a kit first** (search for "modular castle kit" or "modular ruins", and read the licence: CC0 means you may do
anything with it). Learn Blender when you know which piece you are missing. It is the second skill, not the first.

**How is it made that big?** Mostly by *depth*, not width. See [step 3](#3-give-it-height).

**What is the most common beginner's mistake?** Making it pretty before it has been walked. A beautiful room in the wrong place is lost work.

## What a picture like yours is, and what it is not

An AI picture is good for the **mood** and the **order of places**. It is not a plan you can measure:

* It is drawn at a slant, so places further up look closer together than they are.
* It has no heights. The stairs in it show *that* you go up, not how far.
* Small things do not fit. Two flights of stairs next to each other may lead to the same floor in one part and to different floors in another.

So read three things from it, and decide the rest yourself: the places, how they are joined, and the feeling of each.

## The steps

### 1. Write the route down as a list

Before any 3D. For the monastery:

> Cliff Approach -> Outer Yard -> Cloister (fire) -> Halls -> Library -> Bell Tower -> Chapel (boss)
> Shortcut: Cloister -> Outer Yard, opens from the inside only
> Optional: over the great bridge -> East Ruins -> hidden shrine -> ruins in the lake

Next to each place write **one** purpose: "first fight", "rest", "ambush", "find a sword". A place without a purpose can go.

Souls-like levels keep a simple rhythm: *something hard, a rest, a new view, something harder, and a way back that is suddenly short.*
The shortcut matters more than it seems. It turns a long road into a place you know.

### 2. Draw a plan from above, with numbers

On squared paper, or in any drawing program. One square = 10 m. Mark every flat place with its **height above the water**.

Sizes that work for a person 1.85 m tall (these are the ones used in the scene):

| Thing | Size |
|---|---|
| Path | 4 to 5 m wide |
| Dangerous path | under 4 m |
| Door | 2.3 m wide |
| One storey | 5 m high |
| Stairs, one flight | 5 m up over 8 m |
| Yard for a fight with three enemies | 45 x 35 m |
| Boss arena | 34 x 67 m |
| Slope you can walk up comfortably | up to about 20 degrees |

Doors, ceilings and paths are larger than in real life. The camera hangs behind the player, and it needs the room.

### 3. Give it height

This is what makes a place feel grand, and it is the part a flat map hides. The first version of this scene climbed 50 m over 400 m, and it looked like
hills. It was then built again on nearly the same plan:

| Place | First version | Now |
|---|---|---|
| Lake | 2 m | 2 m |
| Start | 6 m | 50 m |
| Outer Yard | 20 m | 68 m |
| Cloister | 30 m | 80 m |
| Great bridge | 34 m | 84 m |
| Halls | 40 m | 102 m |
| Library | 50 m | 122 m |
| Chapel | 55 m | 126 m |

What changed the feeling:

1. **The bottom went down, not only the top up.** The walk itself became only a little longer, but beside the path there are now 50 m of air.
2. **The start is a ledge.** The first thing you see is a drop on both sides and the goal far above.
3. **Something stands higher than you can ever go.** The great towers behind the library cannot be reached. They cost little and make all the rest look larger.
4. **You see where you will be, and later where you were.** From the start you see the bridge. From the bridge you see the start.
5. **Fog lies in the depth, not in the air.** Height fog hides the valley floor, so the eye cannot measure the drop. In the scene: density 0.011 at the
   lake, a third of that 32 m higher.
6. **Small things for scale.** Trees, doors and torches far away tell the eye how large the cliff is.

### 4. Block it out, and walk it

A *blockout* is the level made of plain boxes. In this editor: **Create > Cube**, pull it to size, colour it grey. No textures, no plants.

Then press Play and walk the whole route. Ask:

* Can I get everywhere without getting stuck?
* Do I know where to go without being told?
* Is there a stretch of more than about 20 seconds where nothing happens?
* Do I see something from here that I want to go to?

Change it until it is right. **This step decides whether the level is good**, and it is the cheapest moment to change anything. Professionals spend weeks here.

### 5. Shape the ground

In **Landscape mode**, tab *Manage*, create a terrain. For a level like this choose a small distance between the samples (0.5 m here: 1025 x 1025
samples are 512 x 512 m). With 2 m between them a cliff becomes a ramp.

Then in the tab *Sculpt*, from large to small:

1. **Raise** the whole mountain with a big brush.
2. **Flatten** the terraces. The brush takes the height where you start the stroke, so start on the right one.
3. **Lower** the gorge.
4. **Roughen** and **Erode** the slopes. Never the places people walk on.
5. **Smooth** where a path meets a terrace.

**Terraces and roads are better drawn than brushed.** *Create > Terrace* and *Create > Road* (or Path mode, Shift+6): click one point after the other on the ground, Enter
when done. A terrace is a ring, and the ground inside it goes to its height. A road is made even and painted. Drag a point and the ground follows; what the road
has left is as it was before. So you can change your mind at any time, which a brush does not allow.

* **Ctrl + drag** a point moves it up and down. In the Tools window, under *Point*, is its exact height: type the numbers of your plan there. *All points at this height* makes a
  terrace flat.
* The *Inspector* has the rest under *Ground shape*: how wide the sides are, and whether they are soft, a straight slope or a cliff with ledges.
* Keep a road below 20 degrees where people should walk: 5 m up needs 14 m of road.

**Cliffs become rock by a button.** In the tab *Manage*, under *Cliffs*, press **Rock on steep ground**. Every slope steeper than an angle turns into a rock face with ledges and
cracks, joined to the ground all round. Choose the *Kind of rock*, then how steep, and how far it stands out. It follows when you go on sculpting, people can stand on its ledges and
nobody walks through it. So sculpt the cliffs only roughly: the rock does the rest.

Under *Natural look* are two more things that make ground look less made. *Variation* stops the textures from repeating in rows. *Weather the whole terrain* breaks slopes into ridges
and lets rain cut gullies, everywhere at once. Press it **before** you draw roads and terraces: it changes everything that is not level.

The ground is one height for every spot. So it can make a very steep cliff, but **never a cave or an arch**. Those are models in front of it. (This scene was made before *Cliffs* existed:
it has hundreds of rock faces leant against its cliffs instead.)

In the tab *Paint* give rock to steep ground by a **rule** (Min slope about 40 degrees), and paint only the paths by hand.

You can also make the ground in another program (Gaea and World Machine are made for it, Blender works too), save it as a **16-bit PNG** and choose
it as the terrain's heightmap. The ground of this scene was written by a script, because the plan of step 2 was already numbers.

### 6. Put the buildings on it

A **kit** is a small set of pieces that fit together: a wall, a wall with a window, a door, a broken wall, a corner, a column, an arch, stairs, a floor. This
scene uses about 60 own pieces for everything from the yard to the chapel. The rule that makes a kit work: **every piece has the same width** (4 m here) and its
origin in the same place.

* Turn on snapping, with a step of 4 m, or hold **V** while moving to snap corner to corner.
* Build one good wall group, make it a **prefab**, use it again.
* Ruins are easy: use whole pieces below and broken ones on top.
* Let walls reach **down** into the cliff under a terrace. Without them a building looks as if it had been set down there.

### 7. Water, plants, rocks

Water first (a river digs its bed and changes the ground), then trees, then grass. Rivers bring their stones with them; a lake or a sea gets some on its shore under *Stones* in the
*Inspector*, where their colour, moss and whether they are solid is set too. A **Scatter** places them by rules: not on steep ground, not in water,
not within 4 m of the path (the rule *Distance to objects*, with your roads and terraces as its objects). Rules beat placing by hand, because you will change the ground again.

### 8. Light and mood

Choose **one** colour for the air and **one** for the light, and let them disagree. Here the evening is cold and blue, and every fire is orange. The player walks
towards the warm spots without being told. So put fires where people should go, and leave the wrong way dark.

Set the exposure by hand for such a scene. Otherwise the camera brightens the evening until it looks like noon.

### 9. Sound, names, fights

A place name when you arrive, wind, water that gets louder, the crackle of the fire. An hour of work, and it does more than another hundred models.

Fights come last here, because the engine has no fighting yet. The scene marks where they belong: look for *Plan (fights and finds)* in the Hierarchy.

### 10. Walk it again, and let somebody else walk it

Watch them and say nothing. Where they stop, turn round or fall, the level is unclear.

## How long does it take?

A level this size is work for a team over months. As a first project choose **one** piece: the Cliff Approach and the Outer Yard, with one fire and one shortcut
between them. If that is fun, the rest is more of the same. If it is not, no cathedral will help.

A good order for learning:

1. Copy the scene, delete a wall, put in another. Learn to move about.
2. Build one yard of your own from the kit.
3. Make a small terrain with a cliff, and put your yard on it.
4. Join two places with a way that loops back.
5. Then open Blender, and make the one piece you missed.

## The scene in numbers

Measured on this laptop (Quadro P520) in Release at 1920 x 1080, in six places: 20 to 26 ms for a picture, which is 38 to 50 pictures a second. The cloister, with its columns and fires, costs the most.

* 5367 objects, 60 lamps, 420 rock faces, 267 terrace walls and their lower storeys.
* Every way was run from end to end by a test: the main path takes about three and a half minutes at a run, without a stop or a fight.
* Build Game makes 430 files, 548 MB. The editor opens the scene in about half a minute the first time, while it imports the models.

## What is what in the scene

| In the Hierarchy | What it is |
|---|---|
| A. ... to G. ... | The places of your map |
| The crag | The ground one walks on |
| The mountains around, ... | Four coarse terrains round the first, 2 km wide together. Only to be looked at |
| Stairs | The flights. The invisible ramps over them were needed before characters could climb steps at full speed; they can be deleted |
| Terrace walls | The masonry that goes down into the cliffs |
| Rock faces | Models leant against the ground, for what the ground cannot do |
| The high monastery | Towers one can only see |
| Woods and cliffs | The Scatter: trees, grass, ferns, stones |
| Kept clear | Invisible markers that keep the Scatter off paths and floors. A path does this now without any |
| Plan (fights and finds) | Empty markers: which fight or find belongs where |
