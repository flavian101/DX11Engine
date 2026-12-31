// samples/Forest: the project Game.exe plays when it is run from the build. It opens as the editor and as the game open it, nothing in it
// is missing, and there is something to see and somebody to be: a sky with its light, trees standing on the ground, a player with eyes.
// No GPU: textures are only checked to be there.
#include "assets/AssetNames.h"
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "assets/EngineRoot.h"
#include "project/Project.h"
#include "game/GameProject.h"
#include "physics/ScenePhysics.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneCamera.h"
#include "scene/SceneSerializer.h"
#include "scene/scatter/ScatterComponent.h"
#include "scene/scatter/ScatterGenerator.h"
#include "scene/scatter/ScatterSystem.h"
#include "scene/terrain/TerrainQuery.h"
#include "scene/TransformSystem.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>

using namespace DXEngine;
namespace fs = std::filesystem;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

// The engine's bridge without a device: it notes the texture files that are not there.
struct FileCheckingBridge : EngineAssetBridge
{
    FileCheckingBridge(ModelLibrary& models, ModelImporter& importer, Assets::ImportLog& log, std::string folder)
        : EngineAssetBridge(nullptr, models, importer, log, folder), root(std::move(folder)) {}
    std::string root;
    std::vector<std::string> missing;
    int asked = 0;
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string& name, TextureSlot) override
    {
        ++asked;
        if (!fs::exists(AssetNames::FromStoredPath(name, root))) missing.push_back(name);
        return nullptr;
    }
};

int main()
{
    UseBuiltinComponents();
    EngineRoot::Enter({ fs::path(DX_ENGINE_ROOT) });
    const fs::path folder = fs::path(DX_ENGINE_ROOT).parent_path() / "samples" / "Forest";

    const Project::Opened project = Project::Open(folder);
    CHECK(project.ok);
    std::string error;
    const auto game = FindGameProject({ folder }, &error);
    CHECK(game && error.empty());
    if (!project.ok || !game) return 1;
    CHECK(game->project.startScene == project.info.startScene);              // the editor opens what the game plays

    std::ifstream in(game->project.StartScenePath(game->folder), std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    CHECK(in.good() || in.eof());

    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    FileCheckingBridge bridge(models, importer, log, folder.generic_string());
    Scene scene;
    const SceneSerializer::LoadResult loaded = SceneSerializer::Load(text.str(), scene, bridge);
    CHECK(loaded.ok);
    for (const std::string& name : bridge.missing) std::printf("  missing: %s\n", name.c_str());
    CHECK(bridge.asked > 0 && bridge.missing.empty());
    for (const std::string& w : loaded.warnings) std::printf("  (%s)\n", w.c_str());
    if (!loaded.ok) return 1;
    TransformSystem::Update(scene);
    ScatterSystem::Finish(scene);

    // the sky and its light
    CHECK(scene.GetEnvironment().sky != SceneEnvironment::Sky::None);
    CHECK(scene.Registry().view<SkyboxComponent>().size() == 1);

    // the trees, each with its foot on the ground (a little into it)
    size_t trees = 0, off = 0;
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
    {
        CHECK(RuntimeOf<ScatterComponent>(scene.Registry(), id).placed != nullptr);
        if (!RuntimeOf<ScatterComponent>(scene.Registry(), id).placed) continue;
        for (const ScatterPatch& patch : RuntimeOf<ScatterComponent>(scene.Registry(), id).placed->patches)
            for (const auto& tile : patch.tiles)
                if (tile)
                    for (const auto& matrices : tile->matrices)
                        for (const auto& m : matrices)
                        {
                            float ground = 0.0f;
                            ++trees;
                            off += !TerrainQuery::HeightAt(scene, m._41, m._43, ground) || std::fabs(m._42 - ground) > 0.5f;
                        }
    }
    std::printf("  %zu trees\n", trees);
    CHECK(trees > 100 && off == 0);

    // the player stands on the ground, and the game looks through the eyes
    int players = 0;
    for (auto [id, character, transform] : scene.Registry().view<CharacterControllerComponent, TransformComponent>().each())
    {
        float ground = 0.0f;
        ++players;
        CHECK(TerrainQuery::HeightAt(scene, transform.position.x, transform.position.z, ground) && std::fabs(transform.position.y - ground) < 0.1f);
    }
    int primary = 0;
    for (auto [id, camera] : scene.Registry().view<CameraComponent>().each()) primary += camera.primary;
    CHECK(players == 1 && primary == 1);

    // the player cannot walk through a pine, and the trees cost next to nothing
    ScatterItem* pine = nullptr;
    for (auto [id, s] : scene.Registry().view<ScatterComponent>().each()) if (!s.items.empty()) pine = &s.items[0];
    CHECK(pine && pine->solid == ScatterItem::Solid::Trunk);
    if (pine && players == 1)
    {
        Entity player = scene.Wrap(*scene.Registry().view<CharacterControllerComponent>().begin());
        const DirectX::XMFLOAT3 home = player.Get<TransformComponent>().position;
        DirectX::XMFLOAT3 tree{};
        float least = 1e30f;
        for (auto [id, s] : scene.Registry().view<ScatterComponent>().each())
            for (const ScatterPatch& patch : RuntimeOf<ScatterComponent>(scene.Registry(), id).placed->patches)
                for (const auto& tile : patch.tiles)
                    if (tile)
                        for (const auto& m : tile->matrices[0])
                            if (const float d = std::hypot(m._41 - home.x, m._43 - home.z); d < least) { least = d; tree = { m._41, m._42, m._43 }; }
        // straight at the nearest one and on for as far again; how near its middle that came
        const auto walk = [&](double& ms)
        {
            ScenePhysics physics;
            Entity who = player;
            physics.Begin(scene);
            DirectX::XMFLOAT3 at = home;
            const float dx = (tree.x - home.x) / least * 3.0f, dz = (tree.z - home.z) / least * 3.0f;
            float nearest = 1e30f;
            const int frames = static_cast<int>(least * 2.0f / 3.0f * 60.0f);
            const auto start = std::chrono::steady_clock::now();
            for (int i = 0; i < frames; ++i)
            {
                physics.Update(scene);
                at = physics.MoveCharacter(who, CharacterShape{}, at, { .walk = { dx, 0, dz } }, 1.0f / 60.0f).feet;
                who.Get<TransformComponent>().position = at;
                who.Get<TransformComponent>().MarkDirty();
                TransformSystem::Update(scene);
                nearest = std::min(nearest, std::hypot(at.x - tree.x, at.z - tree.z));
            }
            ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / std::max(frames, 1);
            who.Get<TransformComponent>().position = home;
            who.Get<TransformComponent>().MarkDirty();
            TransformSystem::Update(scene);
            return nearest;
        };
        double with = 0.0, without = 0.0;
        CHECK(walk(with) > 0.35f);
        pine->solid = ScatterItem::Solid::No;
        CHECK(walk(without) < 0.1f);                                         // (so it was the tree that stopped the player)
        std::printf("  the nearest pine is %.1f m away; a frame of physics: %.4f ms with solid trees, %.4f ms without\n", least, with, without);
        CHECK(with - without < 0.5);
    }

    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nThe sample project is fine\n", g_failed);
    return g_failed ? 1 : 0;
}
