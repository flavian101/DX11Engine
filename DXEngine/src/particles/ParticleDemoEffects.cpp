#include "ParticleDemoEffects.h"

namespace DXEngine::Particles {

EmitterSettings CampfireEffect()
{
    EmitterSettings s;
    s.maxParticles = 400;
    s.seed = 7;
    s.spawnRate = 80.0f;
    s.lifetimeMin = 0.9f; s.lifetimeMax = 1.6f;
    s.startVelocity = { 0.0f, 0.8f, 0.0f };
    s.velocityJitter = { 0.25f, 0.2f, 0.25f };
    s.gravity = { 0.0f, 1.5f, 0.0f };          // hot gas accelerates UP
    s.drag = 0.9f;
    s.shape.type = ShapeType::Cone;
    s.shape.radius = 0.25f;
    s.shape.spreadDegrees = 10.0f;
    s.shape.launchSpeedMin = 0.3f; s.shape.launchSpeedMax = 0.8f;
    s.sizeOverLife.keys = { {0.0f, 0.5f}, {0.25f, 1.0f}, {1.0f, 0.15f} };
    s.sizeVariation = 0.35f;
    s.colorOverLife.keys = { {0.0f, {6.0f, 3.2f, 0.8f}}, {0.35f, {3.0f, 0.9f, 0.12f}}, {1.0f, {0.4f, 0.05f, 0.02f}} };   // above 1: HDR, the tone mapper brings it back
    s.alphaOverLife.keys = { {0.0f, 0.0f}, {0.08f, 1.0f}, {0.6f, 0.7f}, {1.0f, 0.0f} };
    s.render.blend = ParticleBlend::Additive;
    s.render.size = 0.9f;
    s.render.softness = 0.3f;
    return s;
}

EmitterSettings DustEffect()
{
    EmitterSettings s;
    s.maxParticles = 200;
    s.seed = 5;
    s.spawnRate = 0.0f;
    s.lifetimeMin = 0.5f; s.lifetimeMax = 1.1f;
    s.startVelocity = { 0.0f, 0.25f, 0.0f };
    s.velocityJitter = { 0.35f, 0.15f, 0.35f };
    s.gravity = { 0.0f, 0.0f, 0.0f };
    s.drag = 2.5f;
    s.windInfluence = 0.4f;
    s.shape.type = ShapeType::Cone;
    s.shape.radius = 0.12f;
    s.shape.spreadDegrees = 70.0f;
    s.shape.launchSpeedMin = 0.1f; s.shape.launchSpeedMax = 0.5f;
    s.sizeOverLife.keys = { {0.0f, 0.5f}, {1.0f, 1.8f} };
    s.sizeVariation = 0.4f;
    s.colorOverLife.keys = { {0.0f, {0.42f, 0.36f, 0.28f}}, {1.0f, {0.40f, 0.35f, 0.28f}} };
    s.alphaOverLife.keys = { {0.0f, 0.0f}, {0.1f, 0.35f}, {1.0f, 0.0f} };
    s.render.blend = ParticleBlend::Alpha;
    s.render.size = 0.25f;
    s.render.softness = 0.1f;
    s.render.lighting = 1.0f;
    s.render.randomRotation = 1.0f;
    return s;
}

EmitterSettings SmokeEffect()
{
    EmitterSettings s;
    s.maxParticles = 200;
    s.seed = 11;
    s.spawnRate = 12.0f;
    s.lifetimeMin = 3.0f; s.lifetimeMax = 5.0f;
    s.startVelocity = { 0.0f, 1.0f, 0.0f };
    s.velocityJitter = { 0.3f, 0.15f, 0.3f };
    s.gravity = { 0.0f, 0.2f, 0.0f };
    s.drag = 0.4f;
    s.shape.type = ShapeType::Cone;
    s.shape.radius = 0.3f;
    s.shape.spreadDegrees = 15.0f;
    s.shape.launchSpeedMin = 0.2f; s.shape.launchSpeedMax = 0.6f;
    s.sizeOverLife.keys = { {0.0f, 0.6f}, {1.0f, 2.6f} };
    s.sizeVariation = 0.3f;
    s.colorOverLife.keys = { {0.0f, {0.35f, 0.33f, 0.30f}}, {1.0f, {0.12f, 0.12f, 0.12f}} };
    s.alphaOverLife.keys = { {0.0f, 0.0f}, {0.15f, 0.5f}, {1.0f, 0.0f} };
    s.render.blend = ParticleBlend::Alpha;
    s.render.size = 1.2f;
    s.render.softness = 0.5f;
    s.render.lighting = 1.0f;
    s.render.randomRotation = 1.0f;
    return s;
}

EmitterSettings EmbersEffect()
{
    EmitterSettings s;
    s.maxParticles = 200;
    s.seed = 21;
    s.spawnRate = 25.0f;
    s.lifetimeMin = 1.2f; s.lifetimeMax = 3.0f;
    s.startVelocity = { 0.0f, 2.8f, 0.0f };
    s.velocityJitter = { 0.9f, 0.9f, 0.9f };
    s.gravity = { 0.0f, -3.5f, 0.0f };
    s.drag = 0.4f;
    s.windInfluence = 0.5f;
    s.shape.type = ShapeType::Cone;
    s.shape.radius = 0.2f;
    s.shape.spreadDegrees = 30.0f;
    s.sizeOverLife.keys = { {0.0f, 1.0f}, {1.0f, 0.5f} };
    s.sizeVariation = 0.4f;
    s.colorOverLife.keys = { {0.0f, {12.0f, 5.0f, 1.0f}}, {0.6f, {8.0f, 1.8f, 0.2f}}, {1.0f, {1.5f, 0.15f, 0.03f}} };
    s.alphaOverLife.keys = { {0.0f, 1.0f}, {0.8f, 1.0f}, {1.0f, 0.0f} };
    s.ground.on = true;
    s.trail.seconds = 0.12f; s.trail.width = 0.5f; s.trail.points = 6;
    s.render.blend = ParticleBlend::Additive;
    s.render.size = 0.045f;
    return s;
}

EmitterSettings MistEffect()
{
    EmitterSettings s;
    s.maxParticles = 120;
    s.seed = 31;
    s.spawnRate = 6.0f;
    s.lifetimeMin = 8.0f; s.lifetimeMax = 14.0f;
    s.startVelocity = { 0.0f, 0.03f, 0.0f };
    s.velocityJitter = { 0.15f, 0.02f, 0.15f };
    s.gravity = { 0.0f, 0.0f, 0.0f };
    s.drag = 0.1f;
    s.windInfluence = 0.05f;
    s.shape.type = ShapeType::Box;
    s.shape.boxSize = { 12.0f, 0.5f, 12.0f };
    s.sizeOverLife.keys = { {0.0f, 0.7f}, {1.0f, 1.4f} };
    s.sizeVariation = 0.4f;
    s.colorOverLife.keys = { {0.0f, {0.7f, 0.74f, 0.8f}}, {1.0f, {0.7f, 0.74f, 0.8f}} };
    s.alphaOverLife.keys = { {0.0f, 0.0f}, {0.3f, 0.08f}, {0.7f, 0.08f}, {1.0f, 0.0f} };
    s.render.blend = ParticleBlend::Alpha;
    s.render.size = 4.0f;
    s.render.softness = 1.5f;
    s.render.lighting = 1.0f;
    s.render.randomRotation = 1.0f;
    return s;
}

EmitterSettings RainEffect()
{
    EmitterSettings s;
    s.maxParticles = 1500;
    s.seed = 41;
    s.spawnRate = 700.0f;
    s.lifetimeMin = s.lifetimeMax = 2.0f;
    s.startVelocity = { 0.0f, -9.0f, 0.0f };
    s.velocityJitter = { 0.2f, 1.0f, 0.2f };
    s.gravity = { 0.0f, 0.0f, 0.0f };
    s.windInfluence = 0.3f;
    s.shape.type = ShapeType::Box;
    s.shape.boxSize = { 14.0f, 1.0f, 14.0f };
    s.colorOverLife.keys = { {0.0f, {0.6f, 0.66f, 0.75f}}, {1.0f, {0.6f, 0.66f, 0.75f}} };
    s.alphaOverLife.keys = { {0.0f, 0.35f}, {1.0f, 0.35f} };
    s.ground.on = true; s.ground.dies = true;
    s.trail.seconds = 0.05f; s.trail.width = 1.0f; s.trail.points = 2;
    s.render.blend = ParticleBlend::Alpha;
    s.render.sort = ParticleSort::Never;           // (thin and pale: nobody sees which is in front)
    s.render.size = 0.02f;
    s.render.lighting = 1.0f;
    return s;
}

}  // namespace DXEngine::Particles
