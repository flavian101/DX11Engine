#pragma once
// How a particle emitter is DRAWN (roadmap P3). Plain data, no Direct3D: it lives inside EmitterSettings so that one preset (P6) or one
// scene entry (P4) holds the whole effect. The numbers that make the effect move are in ParticleSim.h; these only say how it looks.
// Tests: tests/particles/particle_render_tests.cpp.
#include <string>

namespace DXEngine::Particles {

// How a particle's colour joins what is already on the screen.
enum class ParticleBlend : int {
    Alpha = 0,       // in front of what is behind, by its alpha: smoke, dust, leaves. Order matters, so these are sorted far to near.
    Additive = 1,    // added to what is behind: fire, sparks, magic, glow. Order does not matter, so nothing is sorted.
};

// Whether the CPU sorts the particles far to near before they are uploaded.
enum class ParticleSort : int {
    Auto = 0,        // sort when the blend needs it (Alpha), skip when it does not (Additive)
    Always = 1,
    Never = 2,
};

// A sprite sheet: a grid of equal cells, read row by row from the top left. 1 x 1 = no flipbook (one picture).
struct FlipbookSettings {
    int columns = 1, rows = 1;
    int frames = 1;              // how many cells are used (1 .. columns * rows)
    bool overLife = true;        // true: one pass through the frames from birth to death. false: the frames loop at `fps`
    float fps = 12.0f;           // frames per second when it loops
    bool randomStart = false;    // every particle starts at a frame picked from its own random number, so a crowd is not in step
    bool blendFrames = true;     // the shader mixes each frame with the next one (smooth); false = hard steps
};

struct ParticleRenderSettings {
    ParticleBlend blend = ParticleBlend::Alpha;
    ParticleSort sort = ParticleSort::Auto;
    std::string texture;         // an image file: its colour and its alpha are the sprite. Empty = a soft round sprite made in the shader
    FlipbookSettings flipbook;
    float size = 0.5f;           // metres across at a size multiplier of 1 (the size curve of EmitterSettings multiplies it)
    float softness = 0.0f;       // metres: how far before something solid it fades out, instead of being cut off along a hard line (and before the eye). 0 = cut off
    float lighting = 0.0f;       // 0..1: how much its colour is lit by the scene's lights, like a surface's. 0 = it shines by itself, 1 = dark where it is dark
    float randomRotation = 0.0f; // 0..1: each particle is turned by up to this fraction of a full turn, picked from its own random number

    static constexpr int kFlipbookCellsMax = 16;       // columns and rows are each limited to this
    static constexpr float kFpsMax = 240.0f;
    static constexpr float kSizeMax = 1000.0f;
    static constexpr float kSoftnessMax = 100.0f;
    static constexpr std::size_t kTextureNameMax = 260;

    // Puts every field in range; a number that is not finite becomes the default of that field.
    void Clamp();
};

}  // namespace DXEngine::Particles
