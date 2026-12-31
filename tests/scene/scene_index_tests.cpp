// The scene's index (SceneIndex): whatever happens to a scene, it finds at least what walking over every object finds, and not much more; and a picture, its
// shadows and a click are made of the same objects as without it. No GPU.
#include "renderer/Core/ShadowTypes.h"
#include "renderer/Systems/SceneExtraction.h"
#include "renderer/Systems/ShadowMath.h"
#include "renderer/Systems/ShadowPlanner.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Ray.h"
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/SceneIndex.h"
#include "scene/ScenePicking.h"
#include "scene/TransformSystem.h"
#include "scene/ViewVolume.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <set>
#include <unordered_set>
#include <vector>

using namespace DXEngine;
using namespace DirectX;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { if (++g_failed <= 40) std::printf("  FAILED line %d: %s\n", __LINE__, #cond); } } while (0)

static std::shared_ptr<Mesh> Cube(float size) { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreateCube("cube", size)), nullptr); }
static std::shared_ptr<Mesh> Plane(float size) { return std::make_shared<Mesh>(std::shared_ptr<MeshResource>(MeshResource::CreatePlane("plane", size, size)), nullptr); }
static std::shared_ptr<Material> Plain() { static const auto m = std::make_shared<Material>("plain", ShadingModel::Lit); return m; }

static Entity Add(Scene& scene, XMFLOAT3 at, std::shared_ptr<Mesh> mesh, Entity parent = {})
{
    Entity e = scene.CreateEntity("thing", parent);
    e.Get<TransformComponent>().position = at;
    MeshRendererComponent& r = e.Add<MeshRendererComponent>();
    r.mesh = std::move(mesh);
    r.materials = { Plain() };
    return e;
}

static ExtractionCamera Camera_(XMFLOAT3 eye, XMFLOAT3 to, float farZ = 200.0f, bool flat = false)
{
    ExtractionCamera c;
    XMStoreFloat4x4(&c.view, XMMatrixLookToLH(XMLoadFloat3(&eye), XMVector3Normalize(XMLoadFloat3(&to)), XMVectorSet(0.01f, 1, 0.02f, 0)));
    XMStoreFloat4x4(&c.projection, flat ? XMMatrixOrthographicLH(40.0f, 25.0f, 0.1f, farZ) : XMMatrixPerspectiveFovLH(0.9f, 1.6f, 0.1f, farZ));
    c.position = eye;
    c.viewportHeight = 720.0f;
    return c;
}

static DirectX::BoundingSphere SphereOf(const Mesh& mesh, const XMFLOAT4X4& w)
{
    const DXEngine::BoundingSphere& local = mesh.GetBoundingSphere();
    XMFLOAT3 center;
    XMStoreFloat3(&center, XMVector3Transform(XMLoadFloat3(&local.center), XMLoadFloat4x4(&w)));
    const auto length = [](float x, float y, float z) { return std::sqrt(x * x + y * y + z * z); };
    return { center, local.radius * std::max({ length(w._11, w._12, w._13), length(w._21, w._22, w._23), length(w._31, w._32, w._33) }) };
}

static std::set<entt::entity> InView(Scene& scene, const ExtractionCamera& camera, float margin)
{
    std::set<entt::entity> all;
    const ViewVolume view = SceneExtraction::BuildFrustum(camera);
    for (auto [id, t, r] : scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
    {
        if (!r.mesh || !r.mesh->IsValid()) continue;
        DirectX::BoundingSphere s = SphereOf(*r.mesh, t.world);
        s.Radius *= margin;
        if (view.Contains(s) != DISJOINT) all.insert(id);
    }
    return all;
}

static std::vector<entt::entity> Found(Scene& scene, const ExtractionCamera& camera)
{
    const SceneIndex& index = SceneIndex::UpToDate(scene);
    FoundInScene found;
    std::vector<entt::entity> entities;
    index.Find(SceneExtraction::BuildFrustum(camera).Sides(), 1.05f, found);
    index.List(found, entities);
    return entities;
}

static bool Finds(Scene& scene, Entity e, const ExtractionCamera& camera)
{
    const auto found = Found(scene, camera);
    return std::find(found.begin(), found.end(), e.Id()) != found.end();
}

// ------------------------------------------------------------ one change at a time
static void TestWhatHappensToOne()
{
    Scene scene;
    const ExtractionCamera camera = Camera_({ 0, 0, -10 }, { 0, 0, 1 });
    std::vector<Entity> others;
    for (int i = 0; i < 200; ++i) others.push_back(Add(scene, { 1000.0f + 3.0f * i, 0, 0 }, Cube(1)));      // (enough for a tree)
    Entity e = Add(scene, { 500, 0, 0 }, Cube(1));
    const auto now = [&] { TransformSystem::Update(scene); return Finds(scene, e, camera); };
    CHECK(!now());
    CHECK(SceneIndex::UpToDate(scene).GetCounts().nodes > 20 && Found(scene, camera).empty());

    e.Get<TransformComponent>().position = { 0, 0, 0 };               CHECK(now());
    e.Get<TransformComponent>().position = { 30, 0, 0 };              CHECK(!now());
    e.Get<TransformComponent>().scale = { 1, 1, 60 };                 CHECK(now());          // (it reaches as far as its longest side, whatever way that is)
    e.Get<TransformComponent>().scale = { 1, 1, 1 };                  CHECK(!now());

    // another mesh, the same one made anew in place, none, one that is not whole
    e.Get<MeshRendererComponent>().mesh = Cube(60);                   CHECK(now());
    e.Get<MeshRendererComponent>().mesh = Cube(1);                    CHECK(!now());
    e.Get<MeshRendererComponent>().mesh->SetResource(std::shared_ptr<MeshResource>(MeshResource::CreateCube("grown", 60.0f)));
    CHECK(now());
    e.Get<MeshRendererComponent>().mesh->SetResource(nullptr);        CHECK(!now());
    e.Get<MeshRendererComponent>().mesh->SetResource(std::shared_ptr<MeshResource>(MeshResource::CreateCube("again", 60.0f)));
    CHECK(now());
    e.Get<MeshRendererComponent>().mesh = nullptr;                    CHECK(!now());
    e.Get<MeshRendererComponent>().mesh = Cube(1);                    CHECK(!now());

    // its parent
    Entity parent = scene.CreateEntity("parent");
    parent.Get<TransformComponent>().position = { -30, 0, 0 };
    scene.SetParent(e, parent);                                       CHECK(now());
    parent.Get<TransformComponent>().position = { 100, 0, 0 };        CHECK(!now());
    scene.SetParent(e, {});
    e.Get<TransformComponent>().position = { 0, 0, 0 };               CHECK(now());

    // the component, the entity, its number used again
    e.Remove<MeshRendererComponent>();                                CHECK(!now());
    e.Add<MeshRendererComponent>().mesh = Cube(1);                    CHECK(now());
    scene.Registry().remove<TransformComponent>(e.Id());              CHECK(!Finds(scene, e, camera));
    e.Add<TransformComponent>();                                      CHECK(now());
    scene.DestroyEntity(e);                                           CHECK(Found(scene, camera).empty());
    e = Add(scene, { 0, 1, 0 }, Cube(1));                             CHECK(now() && Found(scene, camera).size() == 1);
    scene.DestroyEntity(e);
    e = Add(scene, { 700, 1, 0 }, Cube(1));                           CHECK(!now() && Found(scene, camera).empty());

    // a transform given whole, before and after it is worked out; a matrix by hand
    e.Get<TransformComponent>() = TransformComponent();               CHECK(Finds(scene, e, camera) && now());
    XMFLOAT4X4 away;
    XMStoreFloat4x4(&away, XMMatrixTranslation(400, 0, 0));
    e.Get<TransformComponent>().SetWorld(away);                       CHECK(!Finds(scene, e, camera));

    // numbers no box can be made of: whoever asks has to look for themself
    e.Get<TransformComponent>().position.x = std::numeric_limits<float>::quiet_NaN();      CHECK(now());
    e.Get<TransformComponent>().position.x = 700.0f;                                       CHECK(!now());
    e.Get<TransformComponent>().position.x = std::numeric_limits<float>::infinity();       CHECK(now());
    scene.DestroyEntity(e);                                                                CHECK(Found(scene, camera).empty());

    // the sky and what bones move are always there: they are somewhere else than their entity says
    others[3].Add<SkyboxComponent>();
    others[5].Add<SkinnedMeshComponent>();
    CHECK(Found(scene, camera).size() == 2 && Finds(scene, others[3], camera) && Finds(scene, others[5], camera));
    others[3].Remove<SkyboxComponent>();
    others[5].Remove<SkinnedMeshComponent>();
    CHECK(Found(scene, camera).empty());

    // everything gone, and a new scene in the same place
    scene.Clear();
    CHECK(Found(scene, camera).empty() && SceneIndex::UpToDate(scene).Size() == 0);
    e = Add(scene, { 0, 0, 0 }, Cube(1));
    CHECK(now());
}

// ------------------------------------------------------------ all sorts of things for a long time, against walking over everything
static void TestAgainstWalking()
{
    std::mt19937 random(7);
    const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
    const auto one = [&](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(random); };
    std::vector<std::shared_ptr<Mesh>> meshes;
    for (int i = 0; i < 12; ++i) meshes.push_back(i % 4 == 3 ? Plane(in(1, 9)) : Cube(in(0.2f, 6.0f)));

    Scene scene;
    std::vector<Entity> things;
    size_t found = 0, inView = 0, looks = 0, hits = 0, inReach = 0;
    std::vector<entt::entity> entities;
    std::vector<uint32_t> places;
    FoundInScene some;
    for (int round = 0; round < 700; ++round)
    {
        // ---- a few of everything that can happen
        const int add = things.size() < 900 ? 60 : static_cast<int>(one(8));
        for (int i = 0; i < add; ++i)
        {
            Entity parent = !things.empty() && one(4) == 0 ? things[one(things.size())] : Entity();
            things.push_back(Add(scene, parent ? XMFLOAT3{ in(-5, 5), in(-5, 5), in(-5, 5) } : XMFLOAT3{ in(-150, 150), in(-10, 30), in(-150, 150) }, meshes[one(meshes.size())], parent));
        }
        for (size_t i = 0, n = one(12) + (round % 90 == 0 ? things.size() : 0); i < n; ++i)
        {
            Entity e = things[one(things.size())];
            TransformComponent& t = e.Get<TransformComponent>();
            if (one(2) == 0) t.position = { t.position.x + in(-6, 6), t.position.y + in(-1, 1), t.position.z + in(-6, 6) };
            if (one(3) == 0) XMStoreFloat4(&t.rotation, XMQuaternionRotationRollPitchYaw(in(-3, 3), in(-3, 3), in(-3, 3)));
            if (one(5) == 0) t.scale = { in(-2, 2), in(0.0f, 2), in(0.1f, 3) };
        }
        for (size_t i = 0, n = round % 70 == 69 ? things.size() / 3 : one(3); i < n && things.size() > 50; ++i)
        {
            scene.DestroyEntity(things[one(things.size())]);
            std::erase_if(things, [](const Entity& e) { return !e.IsValid(); });
        }
        if (one(3) == 0) things[one(things.size())].Get<MeshRendererComponent>().mesh = one(5) == 0 ? nullptr : meshes[one(meshes.size())];
        if (one(9) == 0) meshes[one(meshes.size())]->SetResource(std::shared_ptr<MeshResource>(MeshResource::CreateCube("anew", in(0.2f, 6.0f))));
        if (one(6) == 0) { Entity e = things[one(things.size())]; if (e.Has<MeshRendererComponent>()) { const auto r = e.Get<MeshRendererComponent>(); e.Remove<MeshRendererComponent>(); e.Add<MeshRendererComponent>(r); } }
        if (one(5) == 0) { Entity a = things[one(things.size())], b = things[one(things.size())]; scene.SetParent(a, one(2) == 0 ? b : Entity()); }
        TransformSystem::Update(scene);

        // ---- a view
        const ExtractionCamera camera = Camera_({ in(-120, 120), in(0, 20), in(-120, 120) }, { in(-1, 1), in(-0.4f, 0.4f), in(-1, 1) }, in(20, 200), one(3) == 0);
        const std::set<entt::entity> must = InView(scene, camera, 1.05f);
        const SceneIndex& index = SceneIndex::UpToDate(scene);
        index.Find(SceneExtraction::BuildFrustum(camera).Sides(), 1.05f, some);
        index.List(some, entities, &places);
        const std::set<entt::entity> there(entities.begin(), entities.end());
        CHECK(there.size() == entities.size() && places.size() == entities.size());
        CHECK(std::includes(there.begin(), there.end(), must.begin(), must.end()));
        found += there.size(); inView += must.size(); ++looks;
        for (size_t i = 0; i < places.size(); ++i) CHECK(some.Has(places[i]) && (i == 0 || places[i] > places[i - 1]));

        // ---- the order: that of the components, whatever the tree looks like
        size_t at = 0;
        for (const entt::entity id : scene.Registry().view<MeshRendererComponent>()) if (at < entities.size() && entities[at] == id) ++at;
        CHECK(at == entities.size());

        // ---- a ray, against the box of each mesh in its own space
        const Ray ray(XMVectorSet(in(-150, 150), in(0, 25), in(-150, 150), 1), XMVector3Normalize(XMVectorSet(in(-1, 1), one(3) == 0 ? 0.0f : in(-0.2f, 0.2f), one(5) == 0 ? 0.0f : in(-1, 1), 0)));
        index.Find(ray, some);
        index.List(some, entities);
        const std::set<entt::entity> met(entities.begin(), entities.end());
        inReach += met.size();
        for (auto [id, t, r] : scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!r.mesh || !r.mesh->IsValid()) continue;
            XMVECTOR det;
            const XMMATRIX inverse = XMMatrixInverse(&det, t.World());
            if (std::fabs(XMVectorGetX(det)) < 1e-9f) continue;
            const auto& box = r.mesh->GetBoundingBox();
            DirectX::BoundingBox local;
            DirectX::BoundingBox::CreateFromPoints(local, XMLoadFloat3(&box.min), XMLoadFloat3(&box.max));
            const XMVECTOR d = XMVector3TransformNormal(ray.Direction, inverse);
            float distance = 0;
            if (local.Intersects(XMVector3Transform(ray.Origin, inverse), XMVector3Normalize(d), distance)) { CHECK(met.count(id)); ++hits; }
        }
    }
    const SceneIndex::Counts counts = SceneIndex::UpToDate(scene).GetCounts();
    std::printf("  %zu views: %zu in view, %zu found; rays: %zu boxes met, %zu found; %llu boxes made, sorted %llu times; %zu objects at the end\n", looks, inView, found, hits, inReach,
                static_cast<unsigned long long>(counts.moved), static_cast<unsigned long long>(counts.sorted), things.size());
    CHECK(inView > 20000 && hits > 300);
    CHECK(found < inView * 3 / 2);                           // it leaves out nearly all that is out of view
    CHECK(inReach < hits * 6);
    CHECK(counts.sorted < 200);                              // (not in every round)
}

// ------------------------------------------------------------ nothing happened: nothing is made anew
static void TestStillSceneIsLeftAlone()
{
    Scene scene;
    std::vector<Entity> things;
    for (int i = 0; i < 2000; ++i) things.push_back(Add(scene, { 3.0f * (i % 50), 0, 3.0f * (i / 50) }, Cube(1)));
    TransformSystem::Update(scene);
    const SceneIndex::Counts before = SceneIndex::UpToDate(scene).GetCounts();
    CHECK(before.sorted == 1 && before.moved == 2000 && before.loose == 0);
    TransformSystem::Update(scene);
    const SceneIndex::Counts still = SceneIndex::UpToDate(scene).GetCounts();
    CHECK(still.sorted == 1 && still.moved == 2000);
    for (int i = 0; i < 10; ++i) things[i * 7].Get<TransformComponent>().position.y = 1.0f;
    TransformSystem::Update(scene);
    CHECK(SceneIndex::UpToDate(scene).GetCounts().moved == 2010 && SceneIndex::UpToDate(scene).GetCounts().sorted == 1);

    // they all go to other places: sorted again, or every search would open every box
    std::mt19937 random(3);
    for (Entity& e : things) e.Get<TransformComponent>().position = { std::uniform_real_distribution<float>(0, 150)(random), 0, std::uniform_real_distribution<float>(0, 120)(random) };
    TransformSystem::Update(scene);
    CHECK(SceneIndex::UpToDate(scene).GetCounts().sorted == 2);
}

// ------------------------------------------------------------ the picture: the same objects, and the same numbers beside it
static void TestPictureIsTheSame()
{
    std::mt19937 random(11);
    const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
    Scene scene;
    std::vector<Entity> things;
    const auto mesh = Cube(1.5f);
    for (int i = 0; i < 3000; ++i)
    {
        things.push_back(Add(scene, { in(-150, 150), in(0, 10), in(-150, 150) }, i % 40 == 39 ? nullptr : mesh));
        if (i % 17 == 0) things.back().Get<MeshRendererComponent>().visible = false;
        if (i % 13 == 0) things.back().Get<MeshRendererComponent>().castsShadows = false;
    }
    Entity sky = Add(scene, { 9000, 0, 0 }, Cube(50));
    sky.Add<SkyboxComponent>();
    HiddenSet hidden;
    for (int i = 0; i < 3000; i += 29) hidden.insert(static_cast<uint32_t>(things[i].Id()));
    hidden.insert(123456789u);                               // (one that is not there)
    TransformSystem::Update(scene);

    SceneExtraction extraction;
    extraction.SetHidden(&hidden);
    for (int look = 0; look < 40; ++look)
    {
        const ExtractionCamera camera = Camera_({ in(-60, 60), 3, in(-60, 60) }, { in(-1, 1), in(-0.2f, 0.2f), in(-1, 1) }, 120.0f, look % 4 == 3);
        size_t shown = 0;
        std::multiset<float> must, are;
        const std::set<entt::entity> inView = InView(scene, camera, 1.05f);
        for (auto [id, t, r] : scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!r.visible || !r.mesh || hidden.count(static_cast<uint32_t>(id))) continue;
            ++shown;
            if (id != sky.Id() && inView.count(id)) must.insert(t.world._41);
        }
        BatchQueue queue;
        RenderStatistics stats;
        extraction.Extract(scene, camera, queue, stats);
        for (const DrawItem& d : queue.opaque) for (uint32_t i = 0; i < d.instanceCount; ++i) are.insert(queue.instances[d.firstInstance + i].world._41);
        CHECK(must == are && !must.empty());
        CHECK(queue.opaque.size() + queue.background.size() == 2 || queue.opaque.size() == 2);      // (the sky's material is as plain as the others')
        CHECK(stats.objectsSubmitted == shown && stats.objectsCulled == shown - must.size() - 1);

        ExtractionConfig all = extraction.GetConfig();
        all.frustumCulling = false;
        SceneExtraction everything;
        everything.SetConfig(all);
        everything.SetHidden(&hidden);
        RenderStatistics whole;
        everything.Extract(scene, camera, queue, whole);
        CHECK(whole.objectsSubmitted == shown && whole.objectsCulled == 0);
    }
}

// ------------------------------------------------------------ the shadows: each view has what reaches it
static void TestShadowsAreTheSame()
{
    std::mt19937 random(5);
    const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
    Scene scene;
    std::vector<Entity> things;
    const auto mesh = Cube(1.0f);
    for (int i = 0; i < 4000; ++i)
    {
        things.push_back(Add(scene, { in(-150, 150), in(0, 40), in(-150, 150) }, mesh));
        if (i % 11 == 0) things.back().Get<MeshRendererComponent>().castsShadows = false;
    }
    Entity sun = SceneFactory::CreateDirectionalLight(scene, "sun", { -0.4f, -1.0f, 0.3f }, { 1, 1, 1 }, 3.0f);
    sun.Get<LightComponent>().castsShadows = true;
    Entity lamp = SceneFactory::CreatePointLight(scene, "lamp", { 4, 5, 12 }, { 1, 1, 1 }, 20.0f, 25.0f);
    lamp.Get<LightComponent>().castsShadows = true;
    TransformSystem::Update(scene);

    const ShadowSettings settings;
    SceneExtraction extraction;
    ShadowPlanner planner;
    ShadowFrame frame;
    size_t lit = 0;
    for (int look = 0; look < 12; ++look)
    {
        const float a = 0.5f * look;
        const XMFLOAT3 to{ std::sin(a), -0.15f, std::cos(a) };
        const ExtractionCamera camera = Camera_({ 0, 4, 0 }, to, 300.0f);
        RenderStatistics stats;
        planner.Plan(&scene, camera, settings, extraction, frame, stats);
        const uint32_t sunId = static_cast<uint32_t>(entt::to_integral(sun.Id()));

        // the lamp's faces: exactly those whose sphere touches it
        size_t faces = 0;
        std::vector<std::multiset<float>> cascades;
        for (const ShadowView& view : frame.views)
        {
            std::multiset<float> are;
            for (const uint32_t c : view.casters) are.insert(frame.casters[c].world._41);
            if (view.lightId == sunId) { cascades.push_back(are); continue; }
            const uint32_t face = static_cast<uint32_t>(faces++);
            const BoundingFrustum there = ShadowMath::BuildPointFace({ 4, 5, 12 }, face, 25.0f, view.size, std::min(settings.pcfRadius, 3u)).frustum;
            std::multiset<float> must;
            for (auto [id, t, r] : scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
            {
                DirectX::BoundingSphere s = SphereOf(*r.mesh, t.world);
                s.Radius *= 1.05f;
                if (r.castsShadows && there.Intersects(s)) must.insert(t.world._41);
            }
            CHECK(must == are);
            lit += must.size();
        }
        CHECK(faces == 6 || faces == 0);
        CHECK(!cascades.empty());

        // the sun's: whatever stands between it and a place that is seen
        const ViewVolume seen = SceneExtraction::BuildFrustum(camera);
        const XMVECTOR toSun = XMVector3Normalize(XMVectorSet(0.4f, 1.0f, -0.3f, 0));
        size_t between = 0;
        for (auto [id, t, r] : scene.Registry().view<TransformComponent, MeshRendererComponent>().each())
        {
            if (!r.castsShadows) continue;
            const XMVECTOR at = XMLoadFloat4x4(&t.world).r[3];
            bool shades = false;
            for (float k = 0.0f; k < 40.0f && !shades; k += 2.0f)
            {
                XMFLOAT3 p;
                XMStoreFloat3(&p, at - toSun * k);
                const float dx = p.x, dy = p.y - 4.0f, dz = p.z;
                shades = seen.Contains(DirectX::BoundingSphere(p, 0.01f)) == CONTAINS && std::sqrt(dx * dx + dy * dy + dz * dz) < 0.9f * settings.maxDistance;
            }
            if (!shades) continue;
            ++between;
            CHECK(std::any_of(cascades.begin(), cascades.end(), [&](const auto& c) { return c.count(t.world._41) != 0; }));
        }
        CHECK(between > 50);
        CHECK(frame.casters.size() < 2500);                 // and not everything there is
    }
    CHECK(lit > 200);
}

// ------------------------------------------------------------ a click
static void TestClickIsTheSame()
{
    std::mt19937 random(9);
    const auto in = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(random); };
    Scene scene;
    std::vector<Entity> things;
    for (int i = 0; i < 1500; ++i)
    {
        things.push_back(Add(scene, { in(-60, 60), in(0, 20), in(-60, 60) }, i % 5 == 0 ? Plane(3) : Cube(in(0.5f, 3))));
        XMStoreFloat4(&things.back().Get<TransformComponent>().rotation, XMQuaternionRotationRollPitchYaw(in(-3, 3), in(-3, 3), in(-3, 3)));
    }
    TransformSystem::Update(scene);
    int hits = 0;
    for (int i = 0; i < 60; ++i)
    {
        const Ray ray(XMVectorSet(in(-70, 70), in(0, 20), in(-70, 70), 1), XMVector3Normalize(XMVectorSet(in(-1, 1), in(-0.2f, 0.2f), in(-1, 1), 0)));
        const PickResult hit = ScenePicking::Raycast(scene, ray);
        // each object by itself: the nearest of all those answers
        PickResult nearest;
        for (Entity& e : things)
        {
            Scene alone;
            Entity copy = Add(alone, {}, e.Get<MeshRendererComponent>().mesh);
            copy.Get<TransformComponent>().SetWorld(e.Get<TransformComponent>().world);
            const PickResult h = ScenePicking::Raycast(alone, ray);
            if (h && h.distance < nearest.distance) { nearest = h; nearest.entity = e; }
        }
        CHECK(static_cast<bool>(hit) == static_cast<bool>(nearest));
        if (!hit || !nearest) continue;
        ++hits;
        CHECK(hit.entity == nearest.entity && hit.distance == nearest.distance);
    }
    CHECK(hits > 20);
}

int main()
{
    std::printf("what happens to one object\n");        TestWhatHappensToOne();
    std::printf("against walking over everything\n");   TestAgainstWalking();
    std::printf("a scene that stands still\n");         TestStillSceneIsLeftAlone();
    std::printf("the picture\n");                       TestPictureIsTheSame();
    std::printf("the shadows\n");                       TestShadowsAreTheSame();
    std::printf("a click\n");                           TestClickIsTheSame();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
