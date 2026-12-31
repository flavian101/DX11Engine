// ============================================================================
// extraction_benchmark: what it costs the CPU to find what a picture shows, in scenes of many objects. Not a pass/fail test: it prints the times, so that
// a change can be compared before and after on the same machine. No GPU, no window.
//
//   extraction_benchmark [objects ...]        (without any: 1000, 10000 and 50000)
//
// The scene: small things with a parent for every ten of them, spread over a plain (5 m from one to the next, so more of them is a bigger world), of 64
// meshes and 16 materials; a sun with four cascades. The camera stands on the ground in the middle. Timed: finding what is in view, the shadows (what casts
// into each cascade), and a click. Once with everything still, once with one in a hundred moving.
// ============================================================================
#include "renderer/Core/ShadowTypes.h"
#include "renderer/Systems/SceneExtraction.h"
#include "renderer/Systems/ShadowPlanner.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Ray.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/ScenePicking.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

template<class F> static double Middle(int times, F&& f)
{
    std::vector<double> ms;
    for (int i = 0; i < times; ++i)
    {
        const auto t = std::chrono::steady_clock::now();
        f(i);
        ms.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count());
    }
    std::nth_element(ms.begin(), ms.begin() + ms.size() / 2, ms.end());
    return ms[ms.size() / 2];
}

static void Measure(int objects)
{
    Scene scene;
    std::vector<std::shared_ptr<Mesh>> meshes;
    std::vector<std::shared_ptr<Material>> materials;
    for (int i = 0; i < 64; ++i) meshes.push_back(std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 0.5f + 0.02f * i)), nullptr));
    for (int i = 0; i < 16; ++i) materials.push_back(std::make_shared<Material>("m", ShadingModel::Lit));
    const int side = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(objects))));
    const float half = 2.5f * side;
    std::vector<Entity> things;
    Entity parent;
    for (int i = 0; i < objects; ++i)
    {
        if (i % 10 == 0) parent = scene.CreateEntity("Group");
        Entity e = scene.CreateEntity("Thing", parent);
        e.Get<TransformComponent>().position = { 5.0f * (i % side) - half, 0.5f, 5.0f * (i / side) - half };
        MeshRendererComponent& r = e.Add<MeshRendererComponent>();
        r.mesh = meshes[i * 7 % 64];
        r.materials = { materials[i * 5 % 16] };
        things.push_back(e);
    }
    SceneFactory::CreateDirectionalLight(scene, "Sun", { -0.4f, -1.0f, 0.3f }, { 1, 1, 1 }, 3.0f).Get<LightComponent>().castsShadows = true;
    TransformSystem::Update(scene);

    const XMFLOAT3 eye{ 1.0f, 1.8f, 2.0f };
    ExtractionCamera camera;
    XMStoreFloat4x4(&camera.projection, XMMatrixPerspectiveFovLH(1.0f, 16.0f / 9.0f, 0.1f, 1000.0f));
    camera.position = eye;
    camera.viewportHeight = 1080.0f;
    const auto look = [&](int frame)
    {
        const float a = 0.05f * frame;
        XMStoreFloat4x4(&camera.view, XMMatrixLookToLH(XMLoadFloat3(&eye), XMVectorSet(std::sin(a), -0.05f, std::cos(a), 0), XMVectorSet(0, 1, 0, 0)));
    };
    SceneExtraction extraction;
    ExtractionConfig config = extraction.GetConfig();
    config.minScreenSize = 0.003f;
    extraction.SetConfig(config);
    ShadowPlanner planner;
    ShadowSettings shadows;
    BatchQueue queue;
    ShadowFrame frame;
    RenderStatistics stats;
    const int times = std::clamp(2000000 / std::max(objects, 1), 15, 200);
    const auto extract = [&](int i) { look(i); stats = {}; extraction.Extract(scene, camera, queue, stats); };
    const auto plan = [&](int i) { look(i); RenderStatistics s; planner.Plan(&scene, camera, shadows, extraction, frame, s); };
    extract(0); plan(0);

    const double still = Middle(times, extract), shade = Middle(times, plan);
    const double click = Middle(times, [&](int i) { ScenePicking::Raycast(scene, Ray(XMLoadFloat3(&eye), XMVector3Normalize(XMVectorSet(std::sin(0.05f * i), -0.1f, std::cos(0.05f * i), 0)))); });

    double moved = 0.0, transforms = 0.0;
    {
        std::vector<double> a, b;
        for (int i = 0; i < times; ++i)
        {
            for (int k = i % 100; k < objects; k += 100) things[k].Get<TransformComponent>().position.y = 0.5f + 0.4f * std::sin(0.1f * i + k);
            transforms += Middle(1, [&](int) { TransformSystem::Update(scene); });
            a.push_back(Middle(1, [&](int) { extract(i); }));
        }
        std::nth_element(a.begin(), a.begin() + a.size() / 2, a.end());
        moved = a[a.size() / 2];
        transforms /= times;
    }
    std::printf("%7d objects, %5u in view: view %7.3f ms, shadows %7.3f ms (%5zu casters), a click %7.3f ms; one in 100 moves: view %7.3f ms (+ transforms %6.3f ms)\n",
                objects, stats.objectsSubmitted - stats.objectsCulled, still, shade, frame.casters.size(), click, moved, transforms);
}

int main(int argc, char** argv)
{
    std::vector<int> sizes;
    for (int i = 1; i < argc; ++i) sizes.push_back(std::clamp(std::atoi(argv[i]), 1, 1000000));
    if (sizes.empty()) sizes = { 1000, 10000, 50000 };
    for (const int n : sizes) Measure(n);
    return 0;
}
