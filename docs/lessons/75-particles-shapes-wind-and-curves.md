# Lesson 75 - Particles: shapes, wind and curves over a life (P2)

## Understand

P1 gave every particle the same birthplace (the emitter's origin) and the same kind of start. P2 adds three things, and **all three default to "off"**: an effect made with P1 only runs bit for bit as before (the whole P1 test file still passes unchanged, golden numbers included).

**A shape says where a particle is born and which way it is launched.**
- *Point*: at the origin. *Box*: anywhere inside a box. *Cone*: anywhere on the disc that is the cone's base. *Line*: anywhere on a line.
- The shape has an **axis** (its up). The launch direction lies inside a cone of half-angle `spreadDegrees` around it: 0 is straight along the axis, 180 is every direction. The launch speed (a range, m/s) is ADDED to P1's start velocity, so shape and start velocity combine instead of competing.
- The shape works in its own frame (local Y = the axis, local X and Z any right-handed pair, found the same way every time). For the default axis, local X and Z are world X and Z.

**"Evenly" needs a little maths, in two places.**
- *A disc.* Picking the radius evenly crowds the births at the centre, because a ring near the centre has little area. The radius must be `R * sqrt(u)`: then a disc of half the radius holds a quarter of the births. The test measures exactly that (0.25 of 20 000, within 0.015).
- *A cone of directions.* Picking the angle evenly crowds the directions toward the axis, because a thin ring of the sphere near the axis is small. What must be even is **cos(angle)**, between cos(spread) and 1. For a spread of 30 degrees the mean of cos(angle) is (1 + cos 30) / 2 = 0.9330; an angle picked evenly would give 0.9549. The test tells these apart.

**Wind pulls the velocity toward the wind's velocity.** Each step closes the share `1 - exp(-k dt)` of the gap, with k = `windInfluence` (1/s). Like drag this is the same at any step size, and after t seconds the velocity is `w (1 - exp(-k t))`: 10 m/s of wind with k = 2 gives 8.6466 m/s after a second. A first-order version (`k dt`) is close but not the same, and the test is exact enough to tell. A particle that already moves with the wind does not change. `windInfluence` 0 means the wind does not touch it at all, bit for bit.
- `drag` pulls toward rest; `windInfluence` pulls toward the wind. Both can act.
- The scene's wind is a direction in degrees (0 = +X, 90 = +Z) and a speed. `WindVelocity(direction, speed)` turns it into the velocity `SetWind` takes. Reading the scene's own wind is the job of P4.

**Curves over a life.** Size, alpha and colour are lines between keys at `t = age / lifetime` in [0, 1]: the first value before the first key, the last after the last, and two keys at one t make a step. `Clamp` drops keys that are not numbers, puts t in [0, 1], sorts the keys (equal t keeps the order written), limits the values (a size is never negative, an alpha is in [0, 1], a colour may exceed 1 because additive fire is brighter than white), keeps at most 16 keys (the earliest) and repairs an empty curve to its default.

**The curves are not part of the simulation.** `SampleAppearance` computes size, colour and alpha from the ages and the particles' own random numbers, once a frame, into buffers that are reused. Nothing flows back: with or without curves, sampled or not, the particles are the same, bit for bit. Each particle's size is also scaled by `1 + variation * (2r - 1)` with its OWN random number r, so a flame is not made of identical flames.

## The contract that is easy to break

**A shape draws only the random numbers it needs, and always AFTER the five of P1** (lifetime, jitter x y z, random). In order: the position (a Box: x, y, z; a Cone: radius, angle; a Line: along), then, only if it launches, the direction (only if the spread is above 0: how far from the axis, then the angle around it), then the speed (only if min < max). One number too many shifts every particle after it and changes every recorded effect, so a test replays the documented order from the generator for two particles and compares.

## How it was checked

All three test files pass natively, also under AddressSanitizer and UBSan. The shape tests are **statistical** (20 000 births per shape), but the generator is seeded, so they give the same answer every time: the bounds are wide enough to pass with room and narrow enough to fail when the births are spread wrongly.

Then the new code was broken on purpose, 24 ways (a box not centred; a disc without the square root; a launch even in the angle; a launch that replaces instead of adds; a Point with no speed that still draws; a wind pull by `k dt`; a wind that ignores its influence; an unnormalised axis; a curve read past its last key; a step curve on the wrong segment; unsorted keys; keys with NaN kept; a gradient running backwards; an inverted t; and others), and P1's own 14 were run again against the combined code. **The first run missed two** (an extra speed number drawn when min equals max, and an infinite axis), and one of my mutations did not even apply. Both misses were holes in the tests, now closed with the draw-order test and an infinity case. After that all 38 are caught. That says the tests catch those 38 mistakes, not that there are no others.

**Not checked:** nothing here is drawn, nothing has run on a GPU, the scene's wind is not read yet (P4), and the code is compiled with GCC only.

## Check yourself

1. A box has `boxSize` (4, 2, 6), a cone has `radius` 3, and the axis is +Y. What is the highest a particle can be born above the origin in each of them?
2. A particle starts at 6 m/s along X in a wind of 6 m/s along X, `windInfluence` 5. What is its velocity after 2 s, and why?
3. A curve has keys (0, 1) and (0.5, 1) and (0.5, 5) and (1, 5). What does it return at t = 0.4999 and at t = 0.5?
