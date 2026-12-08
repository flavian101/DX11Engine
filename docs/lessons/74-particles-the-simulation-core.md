# Lesson 74 - Particles: the simulation core (P1)

## Understand

**A particle system is a loop with four verbs: be born, age, move, die.** Fire, magic and the mist under a waterfall all do those four things. They differ only in the numbers: how many births a second, how long a life, which way they start, what pulls on them. So the emitter holds numbers and never knows what it is making. A campfire is a preset of the same emitter (P6).

**Why a fixed step.** A frame lasts 16 ms on one machine and 7 ms on another. If a particle moved by "the frame's time" the same effect would look different on each, and a recorded effect could never be repeated. So the emitter simulates in steps of exactly 1/120 s. A frame is a number of whole steps plus a remainder that waits for the next frame. One second cut into 64, 32 or 16 frames gives the same particles, bit for bit (the test compares every number). The price: a frame that is not a whole number of steps can move one step from this frame to the next; the total is never wrong.

**A hitch must not freeze the game.** After a breakpoint the next frame may be 1000 s long, and simulating all of them would stall the frame. One `Update` simulates at most 120 steps (one second) and lets the rest go.

**Seeded random numbers.** The emitter owns a PCG32 generator: 64 bits of state, 32 bits out, integers only, so every machine and compiler gives the same numbers. A random float is 24 of those bits divided by 2^24, so it is exactly k / 2^24 and always in [0, 1). The test checks the first six numbers against the ones published by the generator's author for seed 42. **The order in which a birth draws its numbers is part of every recorded effect** (lifetime, then jitter x, y, z, then the particle's own random number). A test pins that order; change it and every saved effect changes.

**Packed arrays, and what happens when one dies.** Positions are one array, velocities another, ages a third, so the renderer (P3) can copy what it needs straight into a GPU buffer. The arrays hold exactly the living particles. When particle `i` dies, the LAST particle is copied into slot `i` and the arrays get one shorter: no gap and no moving of the others. Two consequences:
- The order of the particles is not kept, and nothing may depend on it.
- The particle that was swapped into slot `i` has not been aged yet in this step, so the loop must look at slot `i` AGAIN, not move on. Skipping it is a bug that shows only as particles living one step longer.

**Birth by rate carries a fraction.** At 100 a second a step makes 0.8333 of a particle. The fraction is kept and added to the next step, so one second gives exactly 100. The `floor` has a tiny offset (1e-9) because a carry that should be 99.99999999999 must not become 99.

**Full means drop, not grow.** At `maxParticles` a birth is skipped and counted (`Dropped()`). A runaway rate then costs a bounded amount of work, and the editor can show the number.

## The motion

Each step: the velocity gets `gravity * h`, then is multiplied by `exp(-drag * h)`, then the position moves with the NEW velocity (semi-implicit Euler). It is not exactly the textbook fall. After n steps of size h the height is `g h^2 n (n + 1) / 2`, which is `g t^2 / 2 + g t h / 2`: after one second at g = -10 that is -5.0417 and not -5. The test pins the exact sum, so a change of scheme cannot slip in unnoticed (moving before the velocity changes gives a different number and fails it).

**Drag as a factor per step.** `exp(-k h)` shrinks a speed by the same share per second whatever the step. With drag 2 and a pull of 10 a fall settles at 4.958 m/s (the fixed point of the step), close to the textbook `g / k = 5`. A coasting 8 m/s with drag 1 is 8 / e = 2.943 m/s after a second.

**Steady state.** If births come at rate r and a life lasts L on average, about r x L particles are alive: 800 a second and a mean life of 0.775 s is 620. The test checks that over a busy run.

## How it was checked

The twelve test groups run natively (nothing here needs a GPU), also under AddressSanitizer and UBSan. Then the code was broken on purpose, fourteen ways, and the tests were run against each broken copy: a kill at `>` instead of `>=`; the swapped-in particle skipped; one array left out of the swap; the fraction of a birth thrown away; the epsilon removed; the draw order changed; the capacity off by one; infinity accepted as a frame time; the position moving before the velocity; drag per step instead of per second; bursts not re-armed in a loop; the remainder of a frame lost; a lifetime range left inverted; bursts left unsorted.

**The first run missed two** (the kill boundary, and the array left out of the swap). Both were real holes in the tests, not in the code. They were closed with a test where seven particles die on exactly the step their age reaches their lifetime, and a naive reference model (one struct per particle, erase to remove) that is compared with the packed arrays step by step, matched by each particle's random number. After that all fourteen are caught. That says the tests catch these fourteen mistakes. It does not say there are no others.

**Not checked:** nothing here is drawn and nothing has run on a GPU. The code is not yet used by the engine, and it has been compiled with GCC, not with MSVC.

## Check yourself

1. At 120 steps a second a particle with a lifetime of 0.01 s lives how many steps? What is the shortest lifetime `Clamp` allows, and why is a lifetime of zero not allowed?
2. A burst at 0.5 s fires in step 60. Why is the step found with `floor(time * 120 + 1e-4)` and not just `time * 120`?
3. Particles spawned in a step are aged and moved in the same step. What would change in the free-fall sum if they were not?
