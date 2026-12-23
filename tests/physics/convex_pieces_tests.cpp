// ============================================================================
// convex_pieces_tests: a model cut into tight pieces (ConvexPieces), and what falls because of it (ColliderShape::Pieces).
//   convex_pieces_tests <corners file> [air]   measures one: binary float triples, three corners a triangle (by hand)
// ============================================================================
#include "physics/ColliderShapes.h"
#include "physics/ConvexPieces.h"
#include "physics/PhysicsShape.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/Mesh.h"
#include "scene/Scene.h"
#include "scene/TransformSystem.h"
#include "physics/RigidBodyComponent.h"
#include <algorithm>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>

using namespace DXEngine;
using namespace DirectX;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

using Corners = std::vector<XMFLOAT3>;

static void Quad(Corners& out, const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c, const XMFLOAT3& d) { out.insert(out.end(), { a, b, c, a, c, d }); }

static void Box(Corners& out, const XMFLOAT3& lo, const XMFLOAT3& hi, bool floor = true)
{
    const XMFLOAT3 p[8] = { { lo.x, lo.y, lo.z }, { hi.x, lo.y, lo.z }, { hi.x, lo.y, hi.z }, { lo.x, lo.y, hi.z }, { lo.x, hi.y, lo.z }, { hi.x, hi.y, lo.z }, { hi.x, hi.y, hi.z }, { lo.x, hi.y, hi.z } };
    if (floor) Quad(out, p[0], p[1], p[2], p[3]);
    Quad(out, p[4], p[7], p[6], p[5]);
    for (int i = 0; i < 4; ++i) Quad(out, p[i], p[(i + 1) % 4], p[(i + 1) % 4 + 4], p[i + 4]);
}

// radius by height, round the y axis
static void Turned(Corners& out, const std::vector<std::pair<float, float>>& outline, const XMFLOAT3& at = {}, int around = 32)
{
    const auto point = [&](size_t i, int k) { const float a = XM_2PI * k / around; return XMFLOAT3{ at.x + outline[i].first * std::cos(a), at.y + outline[i].second, at.z + outline[i].first * std::sin(a) }; };
    for (size_t i = 0; i + 1 < outline.size(); ++i) for (int k = 0; k < around; ++k) Quad(out, point(i, k), point(i + 1, k), point(i + 1, k + 1), point(i, k + 1));
}

static float VolumeOf(const Corners& points) { return PhysicsShapes::HullVolume(points.data(), points.size()); }
static float VolumeOf(const std::vector<Corners>& pieces) { float v = 0; for (const Corners& p : pieces) v += VolumeOf(p); return v; }

// Every corner of the model lies in (or on) the box round some piece, and no piece reaches outside the model's box
static bool Covers(const std::vector<Corners>& pieces, const Corners& model)
{
    struct B { XMVECTOR lo, hi; };
    const auto around = [](const Corners& c) { B b{ XMVectorReplicate(FLT_MAX), XMVectorReplicate(-FLT_MAX) }; for (const XMFLOAT3& p : c) { b.lo = XMVectorMin(b.lo, XMLoadFloat3(&p)); b.hi = XMVectorMax(b.hi, XMLoadFloat3(&p)); } return b; };
    const B whole = around(model);
    const XMVECTOR grain = XMVectorReplicate(1e-3f);
    std::vector<B> boxes;
    for (const Corners& p : pieces)
    {
        boxes.push_back(around(p));
        if (!XMVector3GreaterOrEqual(boxes.back().lo, whole.lo - grain) || !XMVector3LessOrEqual(boxes.back().hi, whole.hi + grain)) return false;
    }
    for (const XMFLOAT3& p : model)
    {
        const XMVECTOR v = XMLoadFloat3(&p);
        bool in = false;
        for (const B& b : boxes) in = in || (XMVector3GreaterOrEqual(v, b.lo - grain) && XMVector3LessOrEqual(v, b.hi + grain));
        if (!in) return false;
    }
    return true;
}

static void TestWhole()
{
    Corners cube, ball, tilted;
    Box(cube, { -1, 0, -1 }, { 1, 2, 1 });
    std::vector<std::pair<float, float>> arc;
    for (int i = 0; i <= 24; ++i) arc.push_back({ std::sin(XM_PI * i / 24), -std::cos(XM_PI * i / 24) });
    Turned(ball, arc);
    const XMMATRIX turn = XMMatrixRotationRollPitchYaw(0.4f, 0.7f, 0.2f);
    for (XMFLOAT3 p : cube) { XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), turn)); tilted.push_back(p); }
    CHECK(ConvexPieces::Split(cube).size() == 1);                 // nothing to gain by cutting these
    CHECK(ConvexPieces::Split(ball).size() == 1);
    CHECK(ConvexPieces::Split(tilted).size() == 1);

    CHECK(ConvexPieces::Split({}).empty());
    CHECK(ConvexPieces::Split(Corners(9, XMFLOAT3{ 1, 1, 1 })).empty());
    CHECK(ConvexPieces::Split({ { NAN, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } }).empty());
    Corners sheet;
    Quad(sheet, { 0, 0, 0 }, { 4, 0, 0 }, { 4, 0, 4 }, { 0, 0, 4 });
    CHECK(ConvexPieces::Split(sheet).size() == 1);
}

static void TestHollows()
{
    // a table: the top and four legs, nothing under it
    Corners table;
    Box(table, { -1, 0.9f, -0.6f }, { 1, 1.0f, 0.6f });
    for (float x : { -0.95f, 0.85f }) for (float z : { -0.55f, 0.45f }) Box(table, { x, 0, z }, { x + 0.1f, 0.95f, z + 0.1f });
    const std::vector<Corners> parts = ConvexPieces::Split(table);
    const float solid = 2 * 0.1f * 1.2f + 4 * 0.01f * 0.9f, wrap = VolumeOf(table);
    std::printf("  table: %zu pieces, %.3f m3 of %.3f (one wrap %.3f)\n", parts.size(), VolumeOf(parts), solid, wrap);
    CHECK(parts.size() == 5 && VolumeOf(parts) < solid * 1.25f && Covers(parts, table));

    // the statue of the bug report: a wide base, a figure, arms up
    Corners statue;
    Turned(statue, { { 0, 0 }, { 2.0f, 0 }, { 2.0f, 0.4f }, { 0, 0.4f } });
    Turned(statue, { { 0.35f, 0.4f }, { 0.3f, 1.4f }, { 0.4f, 2.4f }, { 0.12f, 2.6f }, { 0.2f, 2.9f }, { 0, 3.1f } });
    for (float side : { -1.0f, 1.0f })
    {
        const size_t from = statue.size();
        Turned(statue, { { 0, 0 }, { 0.1f, 0 }, { 0.08f, 1.5f }, { 0, 1.5f } });
        const XMMATRIX up = XMMatrixRotationZ(-0.6f * side) * XMMatrixTranslation(0.3f * side, 2.2f, 0);
        for (size_t i = from; i < statue.size(); ++i) XMStoreFloat3(&statue[i], XMVector3TransformCoord(XMLoadFloat3(&statue[i]), up));
    }
    const std::vector<Corners> figure = ConvexPieces::Split(statue);
    std::printf("  statue: %zu pieces, %.2f m3 (one wrap %.2f)\n", figure.size(), VolumeOf(figure), VolumeOf(statue));
    CHECK(figure.size() >= 4 && figure.size() <= 16 && VolumeOf(figure) < VolumeOf(statue) * 0.5f && Covers(figure, statue));
    // no scanned statue has a floor: open from below it is the same thing
    Corners open, closed;
    Box(open, { -1, 0, -1 }, { 1, 2, 1 }, false);
    CHECK(ConvexPieces::Split(open).size() == 1);

    // a ring: one cut gains nothing, the hole must open all the same
    Corners ring;
    std::vector<std::pair<float, float>> tube;
    for (int i = 0; i <= 12; ++i) tube.push_back({ 2.0f + 0.3f * std::cos(XM_2PI * i / 12), 0.3f * std::sin(XM_2PI * i / 12) });
    Turned(ring, tube, {}, 48);
    const std::vector<Corners> bits = ConvexPieces::Split(ring);
    std::printf("  ring: %zu pieces, %.2f m3 (one wrap %.2f)\n", bits.size(), VolumeOf(bits), VolumeOf(ring));
    CHECK(bits.size() >= 6 && bits.size() <= 16 && VolumeOf(bits) < VolumeOf(ring) * 0.6f && Covers(bits, ring));

    // as many as asked for, however many things there are
    Corners many;
    for (int i = 0; i < 40; ++i) Box(many, { i * 1.0f, 0, (i % 5) * 1.0f }, { i * 1.0f + 0.4f, 0.4f, (i % 5) * 1.0f + 0.4f });
    CHECK(ConvexPieces::Split(many).size() <= 16 && Covers(ConvexPieces::Split(many), many));
    CHECK(ConvexPieces::Split(table, { .mostPieces = 2 }).size() == 2);
    CHECK(ConvexPieces::Split(table, { .mostPieces = 1 }).size() == 1);

    // the same in millimetres and in kilometres
    for (float scale : { 0.001f, 1000.0f })
    {
        Corners sized = table;
        for (XMFLOAT3& p : sized) p = { p.x * scale, p.y * scale, p.z * scale };
        CHECK(ConvexPieces::Split(sized).size() == 5);
    }
}

static void TestCollider()
{
    Corners table;
    Box(table, { -1, 0.9f, -0.6f }, { 1, 1.0f, 0.6f });
    for (float x : { -0.95f, 0.85f }) for (float z : { -0.55f, 0.45f }) Box(table, { x, 0, z }, { x + 0.1f, 0.95f, z + 0.1f });
    auto resource = std::make_shared<MeshResource>("table");
    VertexLayout layout;
    layout.Position();
    layout.Finalize();
    auto vertices = std::make_unique<VertexData>(layout);
    vertices->Resize(table.size());
    auto indices = std::make_unique<IndexData>(IndexType::UInt32);
    for (size_t i = 0; i < table.size(); ++i) { vertices->SetAttribute(i, RHI::VertexAttributeType::Position, table[i]); indices->AddIndex(static_cast<uint32_t>(i)); }
    resource->SetVertexData(std::move(vertices));
    resource->SetIndexData(std::move(indices));

    Scene scene;
    Entity e = scene.CreateEntity("table");
    e.Add<MeshRendererComponent>().mesh = std::make_shared<Mesh>(resource, nullptr);
    ColliderComponent& c = e.Add<ColliderComponent>();
    TransformSystem::Update(scene);
    CHECK(ColliderShapes::Resolve(e, c.shape) == ColliderShape::Triangles);
    e.Add<RigidBodyComponent>();
    CHECK(ColliderShapes::Resolve(e, c.shape) == ColliderShape::Pieces);
    CHECK(ColliderShapes::Resolve(e, ColliderShape::Hull) == ColliderShape::Hull);       // asked for: kept

    ColliderShapes::Pose pose;
    CHECK(ColliderShapes::PoseOf(e.Get<TransformComponent>().world, pose));
    const auto shapeOf = [&](ColliderShape shape)
    {
        const ColliderShapes::Plan plan = ColliderShapes::PlanFor(scene, e, ColliderComponent{ .shape = shape }, pose);
        return ColliderShapes::Make(plan, ColliderShapes::Corners(plan));
    };
    const PhysicsShapePtr pieces = shapeOf(ColliderShape::Automatic), hull = shapeOf(ColliderShape::Hull), stone = PhysicsShapes::Sphere(0.2f);
    CHECK(pieces && hull && stone);
    if (!pieces || !hull) return;
    const XMFLOAT4 straight{ 0, 0, 0, 1 };
    CHECK(PhysicsShapes::Touch(*hull, { 0, 0, 0 }, straight, *stone, { 0, 0.4f, 0 }, straight));
    CHECK(!PhysicsShapes::Touch(*pieces, { 0, 0, 0 }, straight, *stone, { 0, 0.4f, 0 }, straight));       // it lies under the table
    CHECK(PhysicsShapes::Touch(*pieces, { 0, 0, 0 }, straight, *stone, { 0.9f, 0.4f, 0.5f }, straight));  // at a leg
    const std::vector<XMFLOAT3> lines = PhysicsShapes::Lines(*pieces);         // five boxes, where they are
    CHECK(lines.size() >= 5 * 12 * 2 && lines.size() < 400);
    for (const XMFLOAT3& p : lines) CHECK(std::fabs(p.x) < 1.001f && p.y > -0.001f && p.y < 1.001f && std::fabs(p.z) < 0.601f);
}

// A wrap of a great many points leaves most of them out first: it is the same wrap
static void TestHullOfMany()
{
    Corners few, many;
    Box(few, { -3, 0, -0.2f }, { 3, 1, 0.2f });
    std::vector<std::pair<float, float>> arc;
    for (int i = 0; i <= 120; ++i) arc.push_back({ std::sin(XM_PI * i / 120) * 2, 1 - std::cos(XM_PI * i / 120) });
    Turned(many, arc, {}, 160);
    many.insert(many.end(), few.begin(), few.end());
    many.insert(many.end(), many.begin(), many.end());
    const PhysicsShapePtr all = PhysicsShapes::Hull(many);
    CHECK(many.size() > 100'000 && all);
    if (!all) return;
    const auto touches = [&](const XMFLOAT3& at) { return PhysicsShapes::Touch(*all, { 0, 0, 0 }, { 0, 0, 0, 1 }, *PhysicsShapes::Sphere(0.02f), at, { 0, 0, 0, 1 }); };
    CHECK(touches({ 0, 2.01f, 0 }) && !touches({ 0, 2.04f, 0 }));
    CHECK(touches({ 3.01f, 0.99f, 0.19f }) && !touches({ 3.05f, 0.5f, 0 }));        // the corners of the bar stick out of the ball
    CHECK(touches({ 0, 1, 2.01f }) && !touches({ 0, 1, 2.04f }));
}

static int Measure(const char* file, float air)
{
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) { std::printf("cannot read %s\n", file); return 1; }
    Corners corners(static_cast<size_t>(in.tellg()) / sizeof(XMFLOAT3));
    in.seekg(0);
    in.read(reinterpret_cast<char*>(corners.data()), static_cast<std::streamsize>(corners.size() * sizeof(XMFLOAT3)));
    const auto start = std::chrono::steady_clock::now();
    const std::vector<Corners> pieces = ConvexPieces::Split(corners, { .air = air });
    const double split = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::vector<PhysicsShapes::Part> parts;
    size_t points = 0;
    for (const Corners& p : pieces) { points += p.size(); if (auto hull = PhysicsShapes::Hull(p)) parts.push_back({ hull }); }
    const double all = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    std::printf("%zu triangles: %zu pieces in %.0f ms, wrapped after %.0f ms (%zu points); %.3f of one wrap's volume\n", corners.size() / 3, pieces.size(), split, all, points, VolumeOf(pieces) / VolumeOf(corners));
    // how much of the model they cover: its corners that lie in (or within half a percent of its size of) a piece
    XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const XMFLOAT3& p : corners) { lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) }; hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) }; }
    const float size = std::max({ hi.x - lo.x, hi.y - lo.y, hi.z - lo.z });
    const PhysicsShapePtr together = PhysicsShapes::Together(parts), dot = PhysicsShapes::Sphere(size * 0.005f);
    size_t looked = 0, outside = 0;
    XMFLOAT3 ulo = hi, uhi = lo;
    for (size_t i = 0; i < corners.size(); i += std::max<size_t>(corners.size() / 20000, 1))
    {
        ++looked;
        const XMFLOAT3& p = corners[i];
        if (PhysicsShapes::Touch(*together, { 0, 0, 0 }, { 0, 0, 0, 1 }, *dot, p, { 0, 0, 0, 1 })) continue;
        ++outside;
        ulo = { std::min(ulo.x, p.x), std::min(ulo.y, p.y), std::min(ulo.z, p.z) }; uhi = { std::max(uhi.x, p.x), std::max(uhi.y, p.y), std::max(uhi.z, p.z) };
    }
    std::printf("  model %.2f x %.2f x %.2f; %.2f%% of it outside (%.2f %.2f %.2f .. %.2f %.2f %.2f)\n", hi.x - lo.x, hi.y - lo.y, hi.z - lo.z, 100.0 * outside / looked, ulo.x, ulo.y, ulo.z, uhi.x, uhi.y, uhi.z);
    for (const Corners& c : pieces)
    {
        XMFLOAT3 a{ FLT_MAX, FLT_MAX, FLT_MAX }, b{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
        for (const XMFLOAT3& p : c) { a = { std::min(a.x, p.x), std::min(a.y, p.y), std::min(a.z, p.z) }; b = { std::max(b.x, p.x), std::max(b.y, p.y), std::max(b.z, p.z) }; }
        std::printf("    %6.2f %6.2f %6.2f .. %6.2f %6.2f %6.2f   %.3f of the wrap\n", a.x, a.y, a.z, b.x, b.y, b.z, VolumeOf(c) / VolumeOf(corners));
    }
    return 0;
}

int main(int argc, char** argv)
{
    if (argc > 1) return Measure(argv[1], argc > 2 ? static_cast<float>(std::atof(argv[2])) : ConvexPieces::Settings{}.air);
    const auto start = std::chrono::steady_clock::now();
    TestWhole();
    TestHollows();
    TestCollider();
    TestHullOfMany();
    std::printf("convex_pieces_tests: %d failures, %.1f s\n", g_failures, std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    return g_failures ? 1 : 0;
}
