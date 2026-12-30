// Linked copies (Shift+D; scene/LinkedCopies.h, SceneEditing::DuplicateLinked): one object in several places. They share the mesh, the
// materials (overrides too), the rock and the other components; each keeps its transform, name and editor marks. No GPU.
#include "editor/SceneEditing.h"
#include "game/BuiltinComponents.h"
#include "scene/ColliderComponent.h"
#include "scene/Components.h"
#include "scene/LinkedCopies.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneSerializer.h"
#include "scene/EditorFlags.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/TerrainSettings.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include <cstdio>
#include <map>

using namespace DXEngine;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

struct Bridge : IAssetBridge
{
    std::map<std::string, std::shared_ptr<Mesh>> meshes;
    std::map<std::string, std::shared_ptr<Material>> materials;
    std::string NameMesh(const Mesh& mesh) override { for (auto& [n, m] : meshes) if (m.get() == &mesh) return n; return {}; }
    std::string NameMaterial(const Material& material) override { for (auto& [n, m] : materials) if (m.get() == &material) return n; return {}; }
    std::string NameTexture(const RHI::ITexture&, TextureSlot) override { return {}; }
    std::string NameModelOfSkeleton(const Skeleton&) override { return {}; }
    std::shared_ptr<Mesh> ResolveMesh(const std::string& n) override { auto it = meshes.find(n); return it == meshes.end() ? nullptr : it->second; }
    std::shared_ptr<Material> ResolveMaterial(const std::string& n) override { auto it = materials.find(n); return it == materials.end() ? nullptr : it->second; }
    std::shared_ptr<RHI::ITexture> ResolveTexture(const std::string&, TextureSlot) override { return nullptr; }
    std::shared_ptr<ModelAsset> ResolveModel(const std::string&) override { return nullptr; }
};

static std::shared_ptr<Mesh> Cube() { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", 1.0f)), nullptr); }

// a stone: a mesh and an override of a shared ("model") material
static Entity Stone(Scene& scene, const std::shared_ptr<Material>& base, const char* name = "Stone", Entity parent = {})
{
    Entity e = parent.IsValid() ? scene.CreateEntity(name, parent) : scene.CreateEntity(name);
    auto& r = e.Add<MeshRendererComponent>();
    r.mesh = Cube();
    r.materials = { MaterialFactory::CreateOverride(base) };
    return e;
}

static const std::shared_ptr<Material>& MaterialOf(Entity e) { return e.Get<MeshRendererComponent>().materials[0]; }

// Shift+D: the copy shares the mesh and the material override (Ctrl+D gives it an override of its own) and is in the same group;
// where it is and its name are its own.
static void TestDuplicateLinkedShares()
{
    Scene scene;
    auto base = MaterialFactory::CreateLitMaterial("granite");
    Entity stone = Stone(scene, base);
    stone.Get<TransformComponent>().position = { 1, 2, 3 };

    CHECK(SceneEditing::CanDuplicateLinked(scene, stone));
    Entity copy = SceneEditing::DuplicateLinked(scene, stone);
    CHECK(copy.IsValid() && copy != stone);
    CHECK(MaterialOf(copy) == MaterialOf(stone));                                    // one override, shared
    CHECK(copy.Get<MeshRendererComponent>().mesh == stone.Get<MeshRendererComponent>().mesh);
    CHECK(!LinkedCopies::GroupOf(stone).IsNull() && LinkedCopies::GroupOf(copy) == LinkedCopies::GroupOf(stone));
    CHECK(LinkedCopies::Members(scene, LinkedCopies::GroupOf(stone)).size() == 2);
    CHECK(LinkedCopies::Others(scene, copy).size() == 1 && LinkedCopies::Others(scene, copy)[0] == stone);

    // a third, from the copy: the same group
    Entity third = SceneEditing::DuplicateLinked(scene, copy);
    CHECK(LinkedCopies::GroupOf(third) == LinkedCopies::GroupOf(stone) && MaterialOf(third) == MaterialOf(stone));

    // Ctrl+D of a linked copy: an object of its own (no link, its own override)
    Entity plain = SceneEditing::Duplicate(scene, stone);
    CHECK(LinkedCopies::GroupOf(plain).IsNull());
    CHECK(MaterialOf(plain) != MaterialOf(stone) && MaterialOf(plain)->GetParent() == base);
    CHECK(LinkedCopies::Members(scene, LinkedCopies::GroupOf(stone)).size() == 3);
}

// An edit of one reaches the others through Sync: a new override, a changed setting, a component added and taken away. What belongs
// to each copy stays: its place, its name, its mesh's being shown, its editor marks.
static void TestSyncCarriesTheSharedParts()
{
    Scene scene;
    auto base = MaterialFactory::CreateLitMaterial("granite");
    Entity a = Stone(scene, base, "A");
    Entity b = SceneEditing::DuplicateLinked(scene, a);
    b.Get<NameComponent>().name = "B";
    b.Get<TransformComponent>().position = { 5, 0, 0 };
    EditorFlags::SetLocked(b, true);

    // an edit of A (what the Inspector does: a new override, a value) ...
    auto recoloured = MaterialFactory::CreateOverride(base);
    recoloured->SetDiffuseColor({ 1, 0, 0, 1 });
    a.Get<MeshRendererComponent>().materials[0] = recoloured;
    a.Get<MeshRendererComponent>().castsShadows = false;
    a.Get<MeshRendererComponent>().visible = false;                                  // shown or not: each its own
    a.Add<LightComponent>().intensity = 7.0f;
    a.Add<ColliderComponent>().shape = ColliderShape::Hull;
    a.Get<TransformComponent>().position = { -3, 0, 0 };

    CHECK(LinkedCopies::Sync(scene, a) == 1);
    CHECK(MaterialOf(b) == recoloured);
    CHECK(!b.Get<MeshRendererComponent>().castsShadows);
    CHECK(b.Get<MeshRendererComponent>().visible);
    CHECK(b.Has<LightComponent>() && b.Get<LightComponent>().intensity == 7.0f);
    CHECK(b.Has<ColliderComponent>() && b.Get<ColliderComponent>().shape == ColliderShape::Hull);
    CHECK(b.Get<TransformComponent>().position.x == 5.0f);                            // its own place ...
    CHECK(b.Get<NameComponent>().name == "B");                                        // ... name ...
    CHECK(EditorFlags::LockedHere(b) && !EditorFlags::LockedHere(a));                 // ... and marks
    CHECK(LinkedCopies::GroupOf(b) == LinkedCopies::GroupOf(a));                      // still linked

    a.Remove<LightComponent>();
    LinkedCopies::Sync(scene, a);
    CHECK(!b.Has<LightComponent>());

    // SyncFrom: each group once, from the first of the list in it (B, not A)
    b.Get<MeshRendererComponent>().castsShadows = true;
    CHECK(LinkedCopies::SyncFrom(scene, { b, a }) == 1);
    CHECK(a.Get<MeshRendererComponent>().castsShadows);
    CHECK(LinkedCopies::SyncFrom(scene, { scene.CreateEntity("loose") }) == 0);
}

// A rock's shape and sculpt are shared; a camera does not become a second primary one.
static void TestRocksAndCameras()
{
    Scene scene;
    Entity rock = scene.CreateEntity("Rock");
    rock.Add<RockComponent>().shape.seed = 3;
    Entity copy = SceneEditing::DuplicateLinked(scene, rock);
    rock.Get<RockComponent>().shape.seed = 9;
    rock.Get<RockComponent>().sculpt.detail = 4;
    rock.Get<RockComponent>().sculpt.offsets = { { 0.1f, 0, 0 } };
    LinkedCopies::Sync(scene, rock);
    CHECK(copy.Get<RockComponent>().shape.seed == 9);
    CHECK(copy.Get<RockComponent>().sculpt.Same(rock.Get<RockComponent>().sculpt));

    Entity camera = scene.CreateEntity("Camera");
    camera.Add<CameraComponent>().primary = true;
    Entity other = SceneEditing::DuplicateLinked(scene, camera);
    camera.Get<CameraComponent>().fieldOfView = 50.0f;
    LinkedCopies::Sync(scene, camera);
    CHECK(other.Get<CameraComponent>().fieldOfView == 50.0f && !other.Get<CameraComponent>().primary);
    CHECK(camera.Get<CameraComponent>().primary);
}

// A model: each piece is linked to its counterpart in the original (a wheel to its wheel), not to the other pieces.
static void TestPiecesAreLinkedOneToOne()
{
    Scene scene;
    auto base = MaterialFactory::CreateLitMaterial("paint");
    Entity cart = scene.CreateEntity("Cart");
    Entity body = Stone(scene, base, "Body", cart);
    Entity wheel = Stone(scene, base, "Wheel", cart);

    Entity copy = SceneEditing::DuplicateLinked(scene, cart);
    const std::vector<Entity> pieces = scene.GetChildren(copy);
    CHECK(pieces.size() == 2);
    CHECK(LinkedCopies::GroupOf(copy) == LinkedCopies::GroupOf(cart));
    CHECK(LinkedCopies::GroupOf(pieces[0]) == LinkedCopies::GroupOf(body));
    CHECK(LinkedCopies::GroupOf(pieces[1]) == LinkedCopies::GroupOf(wheel));
    CHECK(LinkedCopies::GroupOf(body) != LinkedCopies::GroupOf(wheel));
    CHECK(MaterialOf(pieces[1]) == MaterialOf(wheel));

    // Select linked: every copy of what is listed
    const std::vector<Entity> linked = SceneEditing::LinkedEntities(scene, { wheel });
    CHECK(linked.size() == 2);
    CHECK(SceneEditing::AnyLinked(scene, { cart }) && !SceneEditing::AnyLinked(scene, { scene.CreateEntity("loose") }));
}

// Unlink: its own again, with an override of its own (a change no longer reaches the others). A group left with one is no group.
static void TestUnlink()
{
    Scene scene;
    auto base = MaterialFactory::CreateLitMaterial("granite");
    Entity a = Stone(scene, base, "A");
    Entity b = SceneEditing::DuplicateLinked(scene, a);
    Entity c = SceneEditing::DuplicateLinked(scene, a);

    CHECK(SceneEditing::UnlinkEntities(scene, { c }) == 1);
    CHECK(LinkedCopies::GroupOf(c).IsNull());
    CHECK(MaterialOf(c) != MaterialOf(a) && MaterialOf(c)->GetParent() == base);    // its own override, of the same material
    CHECK(LinkedCopies::GroupOf(a) == LinkedCopies::GroupOf(b));                     // the other two still are one
    CHECK(LinkedCopies::Sync(scene, a) == 1);

    CHECK(SceneEditing::UnlinkEntities(scene, { b }) == 1);
    CHECK(LinkedCopies::GroupOf(a).IsNull());                                        // alone: not a linked copy any more
    CHECK(SceneEditing::UnlinkEntities(scene, { a }) == 0);
}

// What cannot be linked: a terrain (or something with one below it) and the sky.
static void TestWhatCannotBeLinked()
{
    Scene scene;
    TerrainSettings s;
    s.columns = 17; s.rows = 17; s.spacing = 1.0f; s.amplitude = 0.0f;
    Entity ground = SceneFactory::CreateTerrain(scene, nullptr, "ground", s, nullptr);
    Entity holder = scene.CreateEntity("Holder");
    SceneEditing::Reparent(scene, ground, holder);
    Entity sky = scene.CreateEntity("Sky");
    sky.Add<SkyboxComponent>();
    Entity stone = Stone(scene, MaterialFactory::CreateLitMaterial("granite"));

    CHECK(!SceneEditing::CanDuplicateLinked(scene, ground));
    CHECK(!SceneEditing::CanDuplicateLinked(scene, holder));
    CHECK(!SceneEditing::CanDuplicateLinked(scene, sky));
    CHECK(!SceneEditing::DuplicateLinked(scene, holder).IsValid());
    CHECK(SceneEditing::CanDuplicateLinkedAny(scene, { holder, stone }));
    const size_t before = scene.EntityCount();
    CHECK(SceneEditing::DuplicateLinkedEntities(scene, { holder, stone }).size() == 1);      // the stone only
    CHECK(scene.EntityCount() == before + 1);
}

// Saved and loaded: still linked, and still one material override between them (the file writes a shared material once).
static void TestSavedAndLoaded()
{
    Bridge bridge;
    auto base = MaterialFactory::CreateLitMaterial("granite");
    bridge.materials["granite"] = base;
    bridge.meshes["cube"] = Cube();

    Scene scene;
    Entity a = scene.CreateEntity("A");
    a.Add<MeshRendererComponent>().mesh = bridge.meshes["cube"];
    a.Get<MeshRendererComponent>().materials = { MaterialFactory::CreateOverride(base) };
    SceneEditing::DuplicateLinked(scene, a);
    scene.CreateEntity("Loose");

    const auto saved = SceneSerializer::Save(scene, bridge);
    CHECK(saved.warnings.empty());
    CHECK(saved.text.find("\"link\"") != std::string::npos);

    Scene loaded;
    const auto r = SceneSerializer::Load(saved.text, loaded, bridge);
    CHECK(r.ok && r.warnings.empty());
    std::vector<Entity> linked;
    for (auto [id, link] : loaded.Registry().view<LinkComponent>().each()) linked.push_back(loaded.Wrap(id));
    CHECK(linked.size() == 2);
    if (linked.size() == 2)
    {
        CHECK(LinkedCopies::GroupOf(linked[0]) == LinkedCopies::GroupOf(linked[1]));
        CHECK(MaterialOf(linked[0]) == MaterialOf(linked[1]) && MaterialOf(linked[0])->GetParent() == base);
    }
    CHECK(SceneSerializer::Save(loaded, bridge).text == saved.text);                // the same file again

    // a group id that is not one: a warning, and no link
    std::string broken = saved.text;
    const size_t at = broken.find("\"link\": \"");
    if (at != std::string::npos) broken.replace(at + 9, 16, "not-a-group-id!!");
    Scene again;
    const auto r2 = SceneSerializer::Load(broken, again, bridge);
    CHECK(r2.ok && !r2.warnings.empty());
}

// Copies whose mesh could not be loaded stay linked, and stay what they are: an edit of one shares what linked copies share, no more.
static void TestWhatIsNotLoaded()
{
    Bridge bridge;
    auto base = MaterialFactory::CreateLitMaterial("granite");
    bridge.materials["granite"] = base;
    bridge.meshes["cube"] = Cube();
    Scene scene;
    Entity a = Stone(scene, base, "A");
    a.Get<MeshRendererComponent>().mesh = bridge.meshes["cube"];
    Entity b = SceneEditing::DuplicateLinked(scene, a);
    b.Get<NameComponent>().name = "B";
    b.Get<MeshRendererComponent>().visible = false;
    const std::string text = SceneSerializer::Save(scene, bridge).text;
    const auto named = [](Scene& s, const char* name) { for (auto [id, n] : s.Registry().view<NameComponent>().each()) if (n.name == name) return s.Wrap(id); return Entity(); };

    const auto mesh = bridge.meshes["cube"];
    bridge.meshes.clear();
    Scene broken;
    CHECK(SceneSerializer::Load(text, broken, bridge).ok);
    a = named(broken, "A"); b = named(broken, "B");
    CHECK(a.Has<UnloadedComponent>() && b.Has<UnloadedComponent>());
    if (!a.Has<UnloadedComponent>() || !b.Has<UnloadedComponent>()) return;
    b.Get<UnloadedComponent>().parts.push_back({ "animator", "{ \"model\": \"x.fbx\", \"speed\": 2 }", { "x.fbx" } });        // each plays on its own
    a.Get<TransformComponent>().position.x = 9.0f;
    LinkedCopies::Sync(broken, a);
    CHECK(b.Get<UnloadedComponent>().parts.size() == 2 && a.Get<UnloadedComponent>().parts.size() == 1);
    LinkedCopies::Sync(broken, b);
    CHECK(b.Get<UnloadedComponent>().parts.size() == 2 && a.Get<UnloadedComponent>().parts.size() == 1);
    std::erase_if(b.Get<UnloadedComponent>().parts, [](const UnloadedComponent::Part& p) { return p.key == "animator"; });
    // one more linked one, one for itself, and one that is no longer linked
    Entity c = SceneEditing::DuplicateLinked(broken, a), d = SceneEditing::Duplicate(broken, a), e = SceneEditing::DuplicateLinked(broken, a);
    c.Get<NameComponent>().name = "C"; d.Get<NameComponent>().name = "D"; e.Get<NameComponent>().name = "E";
    CHECK(LinkedCopies::Unlink(broken, e));
    const std::string kept = SceneSerializer::Save(broken, bridge).text;

    bridge.meshes["cube"] = mesh;
    Scene back;
    const auto r = SceneSerializer::Load(kept, back, bridge);
    CHECK(r.ok && r.warnings.empty() && r.missing.empty());
    for (const char* name : { "A", "B", "C", "D", "E" }) { CHECK(named(back, name).Has<MeshRendererComponent>()); if (!named(back, name).Has<MeshRendererComponent>()) return; }
    const auto& shared = MaterialOf(named(back, "A"));
    CHECK(MaterialOf(named(back, "B")) == shared && MaterialOf(named(back, "C")) == shared);
    CHECK(MaterialOf(named(back, "D")) != shared && MaterialOf(named(back, "E")) != shared && MaterialOf(named(back, "D")) != MaterialOf(named(back, "E")));
    CHECK(named(back, "A").Get<MeshRendererComponent>().visible && !named(back, "B").Get<MeshRendererComponent>().visible);
}

int main()
{
    UseBuiltinComponents();
    struct { const char* name; void (*fn)(); } tests[] = {
        { "linked: Shift+D shares, Ctrl+D does not",      TestDuplicateLinkedShares },
        { "linked: an edit reaches the others",           TestSyncCarriesTheSharedParts },
        { "linked: what is not loaded",                   TestWhatIsNotLoaded },
        { "linked: rocks and cameras",                    TestRocksAndCameras },
        { "linked: a model's pieces one to one",          TestPiecesAreLinkedOneToOne },
        { "linked: unlink",                               TestUnlink },
        { "linked: what cannot be linked",                TestWhatCannotBeLinked },
        { "linked: saved and loaded",                     TestSavedAndLoaded },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll linked copies tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
