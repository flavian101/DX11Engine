// The code a project begins with (cmake/templates/GameCode.cpp, Tools > Code > Add code to this project): it is built into this program as it stands, and does what
// it says: a component that is saved, and a system that lets an object float up and down.
#include "game/BuiltinComponents.h"
#include "game/GameCode.h"
#include "game/GameSystems.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneSerializer.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(c) do { if (!(c)) { std::printf("  FAILED line %d: %s\n", __LINE__, #c); ++g_failed; } } while (0)

struct NullBridge : IAssetBridge
{
    std::string NameMesh(const Mesh&) override { return ""; }
    std::string NameMaterial(const Material&) override { return ""; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return ""; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return ""; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string&) override { return nullptr; }
    std::shared_ptr<Material> ResolveMaterial(const std::string&) override { return nullptr; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

int main()
{
    UseBuiltinComponents();
    GameRuntime game;
    const std::string error = GameSystems::RegisterWithGame(game, [] { return PlayerInput{}; }, RegisterGameCode);
    CHECK(error.empty());
    if (!error.empty()) std::printf("  %s\n", error.c_str());

    const ComponentType* hover = ComponentRegistry::Get().FindByKey("myGame.hover");
    CHECK(hover && hover->name == "Hover");
    if (!hover) return 1;

    Scene scene;
    NullBridge bridge;
    const auto loaded = SceneSerializer::Load(R"({ "format": "dxengine.scene", "version": 1, "entities": [
        { "id": "00000000000000a1", "name": "Stone", "transform": { "position": [1, 5, 2] }, "myGame.hover": { "height": 0.5 } },
        { "id": "00000000000000a2", "name": "Still" } ] })", scene, bridge);
    CHECK(loaded.ok && loaded.warnings.empty());
    Entity stone, still;
    for (auto [id, name] : scene.Registry().view<NameComponent>().each()) (name.name == "Stone" ? stone : still) = Entity(id, &scene);
    CHECK(stone.IsValid() && still.IsValid() && hover->has(scene, stone.Id()) && !hover->has(scene, still.Id()));
    if (!stone.IsValid() || !still.IsValid()) return 1;

    game.Start(scene);
    float low = 5.0f, high = 5.0f;
    for (int i = 0; i < 120; ++i)                                             // two seconds: once up, down and back
    {
        game.Update(scene, 1.0f / 60.0f);
        const DirectX::XMFLOAT3 p = stone.Get<TransformComponent>().position;
        low = std::min(low, p.y); high = std::max(high, p.y);
        CHECK(p.x == 1.0f && p.z == 2.0f);
    }
    CHECK(std::fabs(high - 5.5f) < 0.005f && std::fabs(low - 4.5f) < 0.005f);
    CHECK(std::fabs(stone.Get<TransformComponent>().position.y - 5.0f) < 0.005f && still.Get<TransformComponent>().position.y == 0.0f);
    game.Stop(scene);
    const std::string text = SceneSerializer::Save(scene, bridge).text;
    CHECK(text.find("\"myGame.hover\"") != std::string::npos && text.find("\"height\"") != std::string::npos && text.find("\"time\"") == std::string::npos);
    std::printf(g_failed ? "%d check(s) FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
