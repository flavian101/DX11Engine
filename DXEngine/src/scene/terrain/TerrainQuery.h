#pragma once
#include "scene/Scene.h"
#include <DirectXMath.h>
#include <vector>

namespace DXEngine
{
    // Where a ray met the ground: which terrain, the point in the world and in that terrain's own space.
    struct TerrainHit
    {
        Entity entity;
        DirectX::XMFLOAT3 point{};          // world
        DirectX::XMFLOAT3 local{};          // the terrain's own space (what brushes and strokes take)
        float distance = 0.0f;              // world metres from the ray's origin
    };

    // ==================================================================
    // TerrainQuery: the one way to ask the world about its ground, for every terrain in the scene, whatever its transform. Brushes,
    // the water tools, spawning and gameplay all ask here, so "the ground under the mouse" means the same thing everywhere.
    //
    // World matrices must be current (TransformSystem::Update). Pure arithmetic on the Heightfields: no meshes, no GPU.
    // ==================================================================
    namespace TerrainQuery
    {
        struct Filter
        {
            const std::vector<Entity>* only = nullptr;   // just these terrains (null = all)
            bool throughHoles = false;                   // picking sees through holes; a brush must not (it has to reach one to fill it)
        };

        // The nearest place, no further than 'maxDistance' metres, where the ray goes from above a terrain's ground to below it.
        // 'direction' need not be a unit vector.
        bool Raycast(Scene& scene, const DirectX::XMFLOAT3& origin, const DirectX::XMFLOAT3& direction, TerrainHit& hit,
                     float maxDistance = 1.0e9f, const Filter& filter = {});

        // The height of the ground at a place of the world. Where terrains overlap it is the one seen from above: the highest that has no hole
        // there (joined ones share their edge, so it is the same there). False where there is no ground. 'terrain', when given, says whose ground it was.
        bool HeightAt(Scene& scene, float x, float z, float& height, const Filter& filter = {}, Entity* terrain = nullptr);

        // The terrain whose ground lies at (x, z) (as HeightAt), or an invalid entity.
        Entity TerrainAt(Scene& scene, float x, float z);
    }
}
