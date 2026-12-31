// Rocks made from settings and sculpted (scene/rock): the ball they are made from, the shape the settings give, the sculpting brushes and
// what happens to sculpting when the detail or the settings change, picking, the mesh and its colours, the Rock component's mesh built
// only when something changed, and a rock kept in a scene file and an undo snapshot. No GPU, no window.
#include "game/BuiltinComponents.h"
#include "project/EngineAssetBridge.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "scene/Components.h"
#include "scene/Scene.h"
#include "scene/SceneSnapshot.h"
#include "scene/rock/Rock.h"
#include "scene/rock/RockComponent.h"
#include "scene/rock/RockJson.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>

using namespace DXEngine;
using DirectX::XMFLOAT3;

static int g_failed = 0;
#define CHECK(cond) do { if (!(cond)) { std::printf("  FAILED line %d: %s\n", __LINE__, #cond); ++g_failed; } } while (0)

static float Distance(const XMFLOAT3& a, const XMFLOAT3& b)
{
    const float x = a.x - b.x, y = a.y - b.y, z = a.z - b.z;
    return std::sqrt(x * x + y * y + z * z);
}

static bool SamePoints(const std::vector<XMFLOAT3>& a, const std::vector<XMFLOAT3>& b)
{
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i].x != b[i].x || a[i].y != b[i].y || a[i].z != b[i].z) return false;
    return true;
}

static float Volume(const RockSurface& s)
{
    double v = 0.0;
    const auto& i = s.ball->indices;
    for (size_t t = 0; t + 2 < i.size(); t += 3)
    {
        const XMFLOAT3 &a = s.positions[i[t]], &b = s.positions[i[t + 1]], &c = s.positions[i[t + 2]];
        v += (a.x * (b.y * c.z - b.z * c.y) - a.y * (b.x * c.z - b.z * c.x) + a.z * (b.x * c.y - b.y * c.x)) / 6.0;
    }
    return static_cast<float>(v);
}

static void TestTheBall()
{
    for (uint32_t d = Rocks::kMinDetail; d <= Rocks::kMaxDetail; ++d)
    {
        const auto ball = Rocks::BallAt(d);
        const size_t points = 10u * (1u << (2 * d)) + 2u, triangles = 20u * (1u << (2 * d));
        CHECK(ball->directions.size() == points && ball->indices.size() == triangles * 3 && ball->parents.size() == points);
        CHECK(ball->neighbourStart.size() == points + 1);
        CHECK(Rocks::BallAt(d) == ball);                                       // made once
        // closed: every edge belongs to two triangles, once each way round
        std::map<std::pair<uint32_t, uint32_t>, int> edges;
        for (size_t t = 0; t + 2 < ball->indices.size(); t += 3)
            for (int k = 0; k < 3; ++k) ++edges[{ ball->indices[t + k], ball->indices[t + (k + 1) % 3] }];
        int open = 0;
        for (const auto& [edge, count] : edges) open += count != 1 || edges.count({ edge.second, edge.first }) != 1;
        CHECK(open == 0);
        if (d > Rocks::kMinDetail)                                             // the coarser ball's points come first, unchanged
        {
            const auto coarser = Rocks::BallAt(d - 1);
            int moved = 0;
            for (size_t i = 0; i < coarser->directions.size(); ++i) moved += Distance(coarser->directions[i], ball->directions[i]) > 1e-6f;
            CHECK(moved == 0);
        }
    }
    RockSurface sphere;                                                        // wound outward: a positive volume
    sphere.ball = Rocks::BallAt(3);
    sphere.positions = sphere.ball->directions;
    CHECK(Volume(sphere) > 4.0f);
}

static void TestTheShape()
{
    RockShape shape;
    const auto a = Rocks::Base(shape), b = Rocks::Base(shape);
    CHECK(SamePoints(a->positions, b->positions));                                        // the same settings, the same rock
    CHECK(Volume(*a) > 0.0f);
    CHECK(std::fabs(a->lowest.y + 0.03f * shape.size.y) < 1e-4f);              // its foot a little below y = 0
    CHECK(a->highest.y > shape.size.y * 0.6f && a->highest.y < shape.size.y * 1.4f);
    CHECK(a->highest.x - a->lowest.x > shape.size.x * 0.6f && a->highest.x - a->lowest.x < shape.size.x * 1.4f);

    RockShape other = shape;
    other.seed = 2;
    CHECK(!SamePoints(Rocks::Base(other)->positions, a->positions));

    // flat faces: with cuts, many points lie on a few planes; the base cut flat holds many points at its lowest height
    RockShape cut = shape;
    cut.faces = 12; cut.cuts = 1.0f; cut.erosion = 0.0f; cut.flatBase = 0.8f;
    const auto c = Rocks::Base(cut);
    int onBase = 0;
    for (const XMFLOAT3& p : c->positions) onBase += p.y < c->lowest.y + 1e-4f;
    CHECK(onBase > 50);

    // a spire is narrower at the top than at the bottom
    RockShape spire = *&Rocks::FindPreset("Spire")->shape;
    spire.lumps = 0.0f; spire.faces = 0; spire.cracks = 0.0f; spire.roughness = 0.0f;
    const auto s = Rocks::Base(spire);
    float top = 0.0f, bottom = 0.0f;
    for (const XMFLOAT3& p : s->positions)
    {
        const float across = std::sqrt(p.x * p.x + p.z * p.z);
        if (p.y > s->highest.y * 0.75f) top = std::max(top, across);
        if (p.y < s->highest.y * 0.35f) bottom = std::max(bottom, across);
    }
    CHECK(top < bottom * 0.8f);

    // every preset makes a closed rock; out-of-range settings are brought back
    for (const Rocks::Preset& p : Rocks::Presets()) CHECK(Volume(*Rocks::Base(p.shape)) > 0.0f);
    RockShape wild;
    wild.size = { -3.0f, NAN, 1e9f }; wild.detail = 40; wild.lumps = 7.0f; wild.faces = 900;
    Rocks::Sanitize(wild);
    CHECK(wild.size.x > 0.0f && wild.size.y == RockShape{}.size.y && wild.size.z <= 200.0f && wild.detail == Rocks::kMaxDetail);
    CHECK(wild.lumps == 1.0f && wild.faces == 24u);
}

static RockSculpting::Dab DabAt(const RockSurface& s, RockSculpting::Tool tool, const XMFLOAT3& from, const XMFLOAT3& toward)
{
    RockSculpting::Dab dab;
    dab.tool = tool;
    float distance = 0.0f;
    XMFLOAT3 normal{};
    const XMFLOAT3 d{ toward.x - from.x, toward.y - from.y, toward.z - from.z };
    const float l = std::sqrt(d.x * d.x + d.y * d.y + d.z * d.z);
    const XMFLOAT3 dir{ d.x / l, d.y / l, d.z / l };
    if (s.Raycast(from, dir, distance, normal))
    {
        dab.centre = { from.x + dir.x * distance, from.y + dir.y * distance, from.z + dir.z * distance };
        dab.normal = normal;
    }
    dab.radius = 0.4f;
    dab.strength = 1.0f;
    dab.dt = 1.0f / 30.0f;
    return dab;
}

static void TestPickingAndSculpting()
{
    RockShape shape;
    shape.detail = 4;
    const auto base = Rocks::Base(shape);
    // picking: a ray from the side hits the near face, one beside the rock misses
    float distance = 0.0f;
    XMFLOAT3 normal{};
    CHECK(base->Raycast({ 10.0f, 0.6f, 0.0f }, { -1, 0, 0 }, distance, normal));
    CHECK(distance > 8.0f && distance < 10.0f && normal.x > 0.3f);
    CHECK(!base->Raycast({ 10.0f, 0.6f, 9.0f }, { -1, 0, 0 }, distance, normal));

    // inflate: the points under the brush move out along their normals, the rest stay
    RockSculpt sculpt;
    const RockSculpting::Dab dab = DabAt(*base, RockSculpting::Tool::Inflate, { 10.0f, 0.6f, 0.0f }, { 0.0f, 0.6f, 0.0f });
    CHECK(RockSculpting::Apply(*base, sculpt, dab));
    CHECK(sculpt.detail == 4 && sculpt.offsets.size() == base->Points() && sculpt.version == 1);
    const auto swollen = Rocks::Sculpted(*base, sculpt);
    int outward = 0, beyond = 0;
    for (size_t i = 0; i < base->Points(); ++i)
    {
        const float moved = Distance(swollen->positions[i], base->positions[i]);
        if (Distance(base->positions[i], dab.centre) >= dab.radius) beyond += moved > 0.0f;
        else if (moved > 0.0f)
        {
            const XMFLOAT3 m{ swollen->positions[i].x - base->positions[i].x, swollen->positions[i].y - base->positions[i].y, swollen->positions[i].z - base->positions[i].z };
            outward += m.x * base->normals[i].x + m.y * base->normals[i].y + m.z * base->normals[i].z > 0.0f;
        }
    }
    CHECK(beyond == 0 && outward > 3);
    CHECK(Volume(*swollen) > Volume(*base));
    RockSculpting::Dab in = dab;
    in.invert = true;                                                          // Shift: in
    RockSculpt deflated;
    RockSculpting::Apply(*base, deflated, in);
    CHECK(Volume(*Rocks::Sculpted(*base, deflated)) < Volume(*base));

    // the sculpt carries over: to a finer ball (new points between their parents), and to other settings (a resized rock stretches it)
    const RockSculpt finer = Rocks::Resampled(sculpt, 5);
    CHECK(finer.offsets.size() == Rocks::BallAt(5)->directions.size());
    bool kept = true;
    for (size_t i = 0; i < sculpt.offsets.size(); ++i) kept = kept && Distance(finer.offsets[i], sculpt.offsets[i]) == 0.0f;
    CHECK(kept);
    const auto& parents = Rocks::BallAt(5)->parents;
    const size_t probe = sculpt.offsets.size() + 10;
    CHECK(Distance(finer.offsets[probe], { (finer.offsets[parents[probe][0]].x + finer.offsets[parents[probe][1]].x) * 0.5f,
                                          (finer.offsets[parents[probe][0]].y + finer.offsets[parents[probe][1]].y) * 0.5f,
                                          (finer.offsets[parents[probe][0]].z + finer.offsets[parents[probe][1]].z) * 0.5f }) < 1e-6f);
    RockShape bigger = shape;
    bigger.size = { shape.size.x * 2.0f, shape.size.y * 2.0f, shape.size.z * 2.0f };
    const auto big = Rocks::Base(bigger), bigSwollen = Rocks::Sculpted(*big, sculpt);
    float most = 0.0f, mostBig = 0.0f;
    for (size_t i = 0; i < base->Points(); ++i)
    {
        most = std::max(most, Distance(swollen->positions[i], base->positions[i]));
        mostBig = std::max(mostBig, Distance(bigSwollen->positions[i], big->positions[i]));
    }
    CHECK(std::fabs(mostBig - 2.0f * most) < 1e-4f);
    RockShape coarser = shape;
    coarser.detail = 3;
    CHECK(Rocks::Sculpted(*Rocks::Base(coarser), sculpt)->Points() == Rocks::BallAt(3)->directions.size());

    // chisel: after a few dabs nothing under the brush stands above the plane chosen at the start; it cut stone away
    RockSculpting::Dab chisel = DabAt(*base, RockSculpting::Tool::Chisel, { 0.0f, 10.0f, 0.0f }, { 0.0f, 0.0f, 0.0f });
    chisel.radius = 0.6f;
    RockSculpting::ChoosePlane(*base, chisel);
    CHECK(chisel.planeNormal.y > 0.5f && chisel.planePoint.y < chisel.centre.y);
    RockSculpt chiselled;
    std::shared_ptr<RockSurface> now = Rocks::Sculpted(*base, chiselled);
    for (int k = 0; k < 20; ++k)
    {
        RockSculpting::Apply(*now, chiselled, chisel);
        now = Rocks::Sculpted(*base, chiselled);
    }
    float above = 0.0f;
    for (size_t i = 0; i < now->Points(); ++i)
        if (Distance(base->positions[i], chisel.centre) < chisel.radius * 0.6f)
        {
            const XMFLOAT3& p = now->positions[i];
            above = std::max(above, (p.x - chisel.planePoint.x) * chisel.planeNormal.x + (p.y - chisel.planePoint.y) * chisel.planeNormal.y
                                    + (p.z - chisel.planePoint.z) * chisel.planeNormal.z);
        }
    CHECK(above < 0.01f);
    CHECK(Volume(*now) < Volume(*base));

    // smooth makes a rough rock less rough; mirror does the same on the other side
    RockShape rough = shape;
    rough.roughness = 1.0f; rough.erosion = 0.0f;
    const auto bumpy = Rocks::Base(rough);
    RockSculpting::Dab smooth = DabAt(*bumpy, RockSculpting::Tool::Smooth, { 10.0f, 0.6f, 0.3f }, { 0.0f, 0.6f, 0.3f });
    smooth.mirror = true;
    RockSculpt smoothed;
    CHECK(RockSculpting::Apply(*bumpy, smoothed, smooth));
    const auto calmer = Rocks::Sculpted(*bumpy, smoothed);
    int mirrored = 0;
    for (size_t i = 0; i < bumpy->Points(); ++i)
        if (Distance(bumpy->positions[i], { -smooth.centre.x, smooth.centre.y, smooth.centre.z }) < smooth.radius * 0.5f)
            mirrored += Distance(calmer->positions[i], bumpy->positions[i]) > 0.0f;
    CHECK(mirrored > 0);

    // a grab moves what is under the brush with it
    RockSculpting::Dab grab = DabAt(*base, RockSculpting::Tool::Grab, { 10.0f, 0.6f, 0.0f }, { 0.0f, 0.6f, 0.0f });
    grab.drag = { 0.3f, 0.0f, 0.0f };
    RockSculpt pulled;
    RockSculpting::Apply(*base, pulled, grab);
    const auto out = Rocks::Sculpted(*base, pulled);
    CHECK(out->highest.x > base->highest.x + 0.1f);
}

static void TestTheMesh()
{
    RockShape shape;
    shape.detail = 4;
    const auto s = Rocks::Base(shape);
    RockLook look;
    const auto mesh = Rocks::MakeMesh(*s, look, shape, nullptr);
    const VertexData* v = mesh->GetResource()->GetVertexData();
    const size_t triangles = s->ball->indices.size() / 3;
    CHECK(mesh->GetIndexCount() == triangles * 3);
    CHECK(v->GetVertexCount() >= s->Points() && v->GetVertexCount() < s->Points() * 3);
    CHECK(v->GetLayout().HasAttribute(RHI::VertexAttributeType::Color0) && v->GetLayout().HasAttribute(RHI::VertexAttributeType::TexCoord0));
    shape.faceted = true;
    CHECK(Rocks::MakeMesh(*s, look, shape, nullptr)->GetVertexCount() == triangles * 3);

    // the colours: the stone's, darker in the hollows; a full cover turns what faces up to the cover's colour
    const auto plain = Rocks::Colors(*s, look, 1);
    float brightest = 0.0f, darkest = 1.0f;
    for (const auto& c : plain) { brightest = std::max(brightest, c.y); darkest = std::min(darkest, c.y); }
    CHECK(brightest < 0.6f && darkest < look.color.y && darkest > 0.0f);
    look.cover = 1.0f;
    look.coverColor = { 0.9f, 0.9f, 0.9f };
    const auto snowy = Rocks::Colors(*s, look, 1);
    int white = 0, up = 0;
    for (size_t i = 0; i < s->Points(); ++i)
        if (s->normals[i].y > 0.9f) { ++up; white += snowy[i].x > 0.5f; }
    CHECK(up > 0 && white > up * 3 / 4);
}

static void TestTheComponent()
{
    Scene scene;
    Entity rock = RockSystem::Create(scene, nullptr, "Slab", 7);
    CHECK(rock.Has<RockComponent>() && rock.Has<MeshRendererComponent>());
    RockComponent& r = rock.Get<RockComponent>();
    MeshRendererComponent& renderer = rock.Get<MeshRendererComponent>();
    CHECK(r.preset == "Slab" && r.shape.seed == 7 && renderer.mesh && renderer.materials.size() == 1);
    const std::shared_ptr<Mesh> first = renderer.mesh;
    CHECK(!RockSystem::Update(scene, nullptr) && renderer.mesh == first);       // nothing changed: nothing built

    r.look.cover = 0.5f;                                                        // the look: a new mesh, the same surface
    const auto surface = rock.Runtime<RockComponent>().surface;
    CHECK(RockSystem::Update(scene, nullptr) && renderer.mesh != first && rock.Runtime<RockComponent>().surface == surface);

    RockSculpting::Dab dab = DabAt(*rock.Runtime<RockComponent>().surface, RockSculpting::Tool::Inflate, { 0.0f, 10.0f, 0.0f }, { 0.0f, 0.0f, 0.0f });
    CHECK(RockSculpting::Apply(*rock.Runtime<RockComponent>().surface, r.sculpt, dab));           // the sculpt: a new surface, the same base
    const auto base = rock.Runtime<RockComponent>().base;
    CHECK(RockSystem::Update(scene, nullptr) && rock.Runtime<RockComponent>().base == base && rock.Runtime<RockComponent>().surface != surface);
    r.shape.lumps = 0.9f;                                                       // the shape: everything again
    CHECK(RockSystem::Update(scene, nullptr) && rock.Runtime<RockComponent>().base != base);

    // a renderer taken away comes back
    rock.Remove<MeshRendererComponent>();
    CHECK(RockSystem::Update(scene, nullptr) && rock.Has<MeshRendererComponent>() && rock.Get<MeshRendererComponent>().mesh);
}

static void TestJson()
{
    Scene scene;
    Entity e = RockSystem::Create(scene, nullptr, "Layered ledge", 3);
    RockComponent& rock = e.Get<RockComponent>();
    RockSculpting::Dab dab = DabAt(*e.Runtime<RockComponent>().surface, RockSculpting::Tool::Inflate, { 0.0f, 10.0f, 0.0f }, { 0.0f, 0.0f, 0.0f });
    RockSculpting::Apply(*e.Runtime<RockComponent>().surface, rock.sculpt, dab);
    rock.look.cover = 0.3f;
    rock.shape.faceted = true;

    const Json::Value j = RockJson::ToJson(rock);
    std::string warning;
    const RockComponent back = RockJson::FromJson(j, &warning);
    CHECK(warning.empty());
    CHECK(back.shape == rock.shape && back.look == rock.look && back.preset == rock.preset);
    CHECK(back.sculpt.detail == rock.sculpt.detail && back.sculpt.offsets.size() == rock.sculpt.offsets.size());
    float worst = 0.0f;
    for (size_t i = 0; i < rock.sculpt.offsets.size() && i < back.sculpt.offsets.size(); ++i)
        worst = std::max(worst, Distance(rock.sculpt.offsets[i], back.sculpt.offsets[i]));
    CHECK(worst < 1.0f / 16384.0f);
    CHECK(RockJson::ToJson(back).Dump() == j.Dump());                           // and written again, the same text

    // nothing moved: no sculpt written; a broken sculpt is said, and left out
    RockComponent plain;
    CHECK(!RockJson::ToJson(plain).Has("sculpt"));
    Json::Value broken = j;
    Json::Value sculpt = j["sculpt"];
    sculpt.Set("points", "!!not base64!!");
    broken.Set("sculpt", sculpt);
    std::string said;
    CHECK(RockJson::FromJson(broken, &said).sculpt.Empty() && !said.empty());
}

static void TestARockIsSavedWithTheScene()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();

    Scene scene;
    Entity e = RockSystem::Create(scene, nullptr, "Boulder", 11);
    RockComponent& rock = e.Get<RockComponent>();
    RockSculpting::Dab dab = DabAt(*e.Runtime<RockComponent>().surface, RockSculpting::Tool::Chisel, { 0.0f, 10.0f, 0.0f }, { 0.0f, 0.0f, 0.0f });
    RockSculpting::ChoosePlane(*e.Runtime<RockComponent>().surface, dab);
    RockSculpting::Apply(*e.Runtime<RockComponent>().surface, rock.sculpt, dab);
    e.Get<MeshRendererComponent>().materials[0]->SetRoughness(0.5f);
    const RockComponent before = rock;

    SceneSnapshot snapshot;
    EngineAssetBridge take(nullptr, models, importer, log, root);
    const auto taken = snapshot.Take(scene, take);
    CHECK(taken.ok);
    CHECK(snapshot.Text().find("\"rockMesh\"") != std::string::npos);
    rock.shape.seed = 99;
    rock.sculpt = {};

    EngineAssetBridge back(nullptr, models, importer, log, root);
    const auto restored = snapshot.Restore(scene, back);
    CHECK(restored.ok && restored.warnings.empty());
    int rocks = 0;
    for (auto [id, r] : scene.Registry().view<RockComponent>().each())
    {
        ++rocks;
        CHECK(r.shape == before.shape && r.look == before.look);
        CHECK(!r.sculpt.Empty() && r.sculpt.detail == before.sculpt.detail && r.sculpt.offsets.size() == before.sculpt.offsets.size());
        float worst = 0.0f;                                                     // (to 1/16384 of its size)
        for (size_t i = 0; i < r.sculpt.offsets.size() && i < before.sculpt.offsets.size(); ++i)
            worst = std::max(worst, Distance(r.sculpt.offsets[i], before.sculpt.offsets[i]));
        CHECK(worst < 1.0f / 16384.0f);
        Entity loaded(id, &scene);
        CHECK(loaded.Has<MeshRendererComponent>() && !loaded.Get<MeshRendererComponent>().mesh);       // built by the system, not loaded
        CHECK(loaded.Get<MeshRendererComponent>().materials.size() == 1 && loaded.Get<MeshRendererComponent>().materials[0]
              && loaded.Get<MeshRendererComponent>().materials[0]->GetRoughness() == 0.5f);
    }
    CHECK(rocks == 1);
    CHECK(RockSystem::Update(scene, nullptr));
    for (auto [id, r] : scene.Registry().view<MeshRendererComponent>().each()) CHECK(r.mesh != nullptr);
}

// Undo / leaving the game puts the scene back from text: a rock that is the same stone takes back the mesh already made instead of
// being made again (a tenth of a second or more each); one that is not the same is made again.
static void TestUndoTakesBackTheMeshesMade()
{
    ModelLibrary models;
    ModelImporter importer;
    Assets::ImportLog log;
    const std::string root = std::filesystem::current_path().generic_string();
    EngineAssetBridge bridge(nullptr, models, importer, log, root);

    Scene scene;
    Entity a = RockSystem::Create(scene, nullptr, "Boulder", 11);
    Entity b = RockSystem::Create(scene, nullptr, "Boulder", 12);
    const Uuid idA = scene.GetUuid(a), idB = scene.GetUuid(b);
    const std::shared_ptr<Mesh> meshA = a.Get<MeshRendererComponent>().mesh, meshB = b.Get<MeshRendererComponent>().mesh;
    CHECK(meshA && meshB && meshA != meshB);

    SceneSnapshot snapshot;
    CHECK(snapshot.Take(scene, bridge).ok);
    CHECK(snapshot.Restore(scene, bridge).ok);
    CHECK(RockSystem::KeptCount(scene) == 2);
    CHECK(!RockSystem::Update(scene, nullptr));                       // nothing made
    CHECK(RockSystem::KeptCount(scene) == 0);                         // and nothing kept any longer
    CHECK(scene.FindByUuid(idA).Get<MeshRendererComponent>().mesh == meshA);
    CHECK(scene.FindByUuid(idB).Get<MeshRendererComponent>().mesh == meshB);

    // the first rock changed after the snapshot: put back, it is the old stone again, not the one built since
    Entity changed = scene.FindByUuid(idA);
    changed.Get<RockComponent>().shape.seed = 99;
    CHECK(RockSystem::Update(scene, nullptr));
    const std::shared_ptr<Mesh> meshChanged = changed.Get<MeshRendererComponent>().mesh;
    CHECK(snapshot.Restore(scene, bridge).ok);
    CHECK(RockSystem::Update(scene, nullptr));                        // the first one made again
    Entity backA = scene.FindByUuid(idA);
    CHECK(backA.Get<RockComponent>().shape.seed == 11);
    CHECK(backA.Get<MeshRendererComponent>().mesh && backA.Get<MeshRendererComponent>().mesh != meshChanged);
    CHECK(scene.FindByUuid(idB).Get<MeshRendererComponent>().mesh == meshB);
}

int main()
{
    UseBuiltinComponents();
    const struct { const char* name; void (*fn)(); } tests[] = {
        { "rock: the ball",                       TestTheBall },
        { "rock: the shape",                      TestTheShape },
        { "rock: picking and sculpting",          TestPickingAndSculpting },
        { "rock: the mesh and its colours",       TestTheMesh },
        { "rock: the component",                  TestTheComponent },
        { "rock: json",                           TestJson },
        { "rock: saved with the scene",           TestARockIsSavedWithTheScene },
        { "rock: undo takes back the meshes made", TestUndoTakesBackTheMeshesMade },
    };
    for (auto& t : tests)
    {
        const int before = g_failed;
        t.fn();
        std::printf("%s  %s\n", g_failed == before ? "PASS" : "FAIL", t.name);
    }
    std::printf(g_failed ? "\n%d check(s) FAILED\n" : "\nAll rock tests passed\n", g_failed);
    return g_failed ? 1 : 0;
}
