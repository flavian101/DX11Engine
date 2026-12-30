// ============================================================================
// model_report: not a test. What the engine makes of model files: what came in, what it said about it, how long it took and what it takes.
//   model_report <project folder> <model, relative to it> [more ...] [--scene <scene to write, relative to it>] [--time <hour>] [--exposure <stops>]
//                [--player x y z turn]
//
// --scene puts an instance of each, where the file has it, into a scene with a sky (at that hour) and, with --player, somebody who walks there
// (metres, degrees): a building that comes in several files is a scene to open in the editor, to measure (scene_benchmark) and to play. What is
// under and around that person is said too: whether its collision came along.
// Without it the project is only read (but for its .cache). Needs a D3D11 device; without arguments it prints SKIPPED and exits 0.
// ============================================================================
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/EngineRoot.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelCache.h"
#include "assets/model/ModelLoaderAdapter.h"
#include "scene/ColliderComponent.h"
#include "physics/ScenePhysics.h"
#include "renderer/Environment/SceneEnvironmentSync.h"
#include "renderer/Renderer.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/texture/TextureCache.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include "RHI/GraphicsDevice.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/TransformSystem.h"
#include <Windows.h>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <vector>

using namespace DXEngine;

int main(int argc, char** argv)
{
    UseBuiltinComponents();
    if (argc < 3) { std::printf("SKIPPED: model_report <project folder> <model> ...\n"); return 0; }
    const std::filesystem::path folder = std::filesystem::absolute(argv[1]);
    std::vector<std::string> files;
    std::string sceneFile;
    float hour = 10.0f, exposure = 0.0f, player[4] = {};
    bool somebody = false;
    for (int i = 2; i < argc; ++i)
    {
        const std::string a = argv[i];
        if (a == "--scene" && i + 1 < argc) sceneFile = argv[++i];
        else if (a == "--time" && i + 1 < argc) hour = std::strtof(argv[++i], nullptr);
        else if (a == "--exposure" && i + 1 < argc) exposure = std::strtof(argv[++i], nullptr);
        else if (a == "--player" && i + 4 < argc) { somebody = true; for (float& v : player) v = std::strtof(argv[++i], nullptr); }
        else files.push_back(a);
    }

    std::filesystem::current_path(std::filesystem::path(SHADER_DIR).parent_path().parent_path().parent_path());
    HWND window = CreateWindowExA(0, "STATIC", "model report", WS_OVERLAPPEDWINDOW, 0, 0, 320, 200, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    Renderer renderer;
    if (!window || !renderer.Init(window, 320, 200)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }
    const auto device = renderer.GetDevice();
    ModelCache::SetDirectory((folder / ".cache" / "models").string());
    TextureCache::SetDirectory((folder / ".cache" / "textures").string());

    int failed = 0;
    {
        Scene scene;
        ModelLibrary models;
        ModelImporter importer;
        Assets::ImportLog log;
        const auto shared = ModelLoader::MakeShared();
        importer.SetLoadFunction(MakeModelLoaderFunction([device] { return device; }, shared));

        if (!sceneFile.empty())
        {
            SceneEnvironment environment;
            environment.sky = SceneEnvironment::Sky::Procedural;
            environment.exposureEV = exposure;
            Environment::SetTimeOfDay(environment, hour);
            scene.SetEnvironment(environment);
            SceneFactory::CreateSky(scene, device, {});
        }

        std::printf("%-22s %7s %7s %7s %9s %6s %7s %6s %7s %9s\n", "model", "nodes", "meshes", "drawn", "triangles", "mats", "lights", "solid", "effects", "seconds");
        std::map<std::string, int> warnings;
        for (const std::string& file : files)
        {
            const std::string path = (folder / file).generic_string();
            const ModelImporter::Result result = importer.Import(models, log, path);
            if (!result.model) { std::printf("FAIL %s: %s\n", file.c_str(), result.message.c_str()); ++failed; continue; }
            const ModelAsset& asset = *result.model->asset;
            size_t drawn = 0, triangles = 0;
            for (const ModelNode& node : asset.nodes)
                if (node.seen) for (const uint32_t mesh : node.meshes) { ++drawn; triangles += asset.meshes[mesh].mesh->GetResource()->GetLodTriangleCount(0); }
            std::printf("%-22s %7zu %7zu %7zu %9zu %6zu %7zu %6zu %7zu %8.2f%s\n", result.model->name.c_str(), asset.nodes.size(), asset.meshes.size(), drawn, triangles,
                        asset.materials.size(), asset.lights.size(), asset.GetSolidCount(), asset.effects.size(), asset.loadTimes.total, asset.loadTimes.cooked ? " (kept ready)" : "");
            for (const std::string& w : asset.warnings) ++warnings[w];
            if (sceneFile.empty()) continue;
            const std::filesystem::path here = std::filesystem::current_path();
            std::filesystem::current_path(folder);              // (as a program that has the project open)
            SceneFactory::Instantiate(scene, result.model->asset, result.model->name);
            std::filesystem::current_path(here);
        }
        bool ownSun = false;                                    // (a model that brings one is lit by it)
        for (auto [id, light] : scene.Registry().view<LightComponent>().each()) ownSun |= light.type == LightType::Directional;
        if (!sceneFile.empty() && !ownSun)
        {
            Environment::EnsureCelestialLights(scene);
            Environment::DriveCelestialLights(scene);
        }
        for (const auto& [text, times] : warnings) std::printf("  %3d x %s\n", times, text.c_str());
        const RHI::IGraphicsDevice::MemoryStats m = device->GetMemoryStats();
        std::printf("%u textures, %.0f MB; the card: %.0f of %.0f MB\n", m.textureCount, m.textureMemory / 1048576.0, m.inUse / 1048576.0, m.budget / 1048576.0);

        if (!sceneFile.empty())
        {
            if (somebody)
            {
                Entity who = SceneFactory::CreatePlayer(scene, { player[0], player[1], player[2] });
                who.Get<TransformComponent>().SetEulerDegrees(0.0f, player[3], 0.0f);
                TransformSystem::Update(scene);
                ScenePhysics physics;
                physics.Begin(scene);
                std::printf("%zu things are solid\n", physics.SolidCount());
                const float turn = DirectX::XMConvertToRadians(player[3]), s = std::sin(turn), c = std::cos(turn);
                const std::pair<const char*, DirectX::XMFLOAT3> ways[] = { { "under", { 0, -1, 0 } }, { "above", { 0, 1, 0 } }, { "ahead", { s, 0, c } }, { "behind", { -s, 0, -c } }, { "right", { c, 0, -s } }, { "left", { -c, 0, s } } };
                for (const auto& [name, way] : ways)
                {
                    PhysicsHit hit;
                    if (physics.Raycast({ player[0], player[1] + 1.0f, player[2] }, way, 500.0f, hit))
                        std::printf("  %-7s %7.2f m  %s\n", name, hit.distance, ScenePhysics::EntityOf(scene, hit).Get<NameComponent>().name.c_str());
                    else std::printf("  %-7s nothing\n", name);
                }
                physics.End();
            }
            EngineAssetBridge bridge(device, models, importer, log, folder.generic_string());
            const SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge);
            for (const std::string& w : saved.warnings) std::printf("  scene: %s\n", w.c_str());
            std::filesystem::create_directories((folder / sceneFile).parent_path());
            std::ofstream out(folder / sceneFile, std::ios::binary);
            out << saved.text;
            out.close();
            if (!out) { std::printf("FAIL: '%s' could not be written\n", sceneFile.c_str()); ++failed; }
            else std::printf("wrote %s\n", sceneFile.c_str());
        }
        ModelCache::WaitForWrites();
    }
    renderer.Shutdown();
    return failed ? 1 : 0;
}
