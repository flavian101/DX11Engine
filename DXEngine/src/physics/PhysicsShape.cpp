#include "dxpch.h"
#include "JoltCommon.h"
#include "core/Log.h"
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/UnorderedSet.h>
#include <Jolt/Geometry/ConvexHullBuilder.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/CollisionDispatch.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/DecoratedShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/Shape/StaticCompoundShape.h>
#include <Jolt/RegisterTypes.h>
#include <meshoptimizer.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <functional>
#include <unordered_map>
#include <unordered_set>

namespace DXEngine
{
    using DirectX::XMFLOAT3;

    namespace
    {
        void JoltTrace(const char* format, ...)
        {
            char text[1024];
            va_list list;
            va_start(list, format);
            vsnprintf(text, sizeof text, format, list);
            va_end(list);
            Log::Warning("Physics", text);
        }

#ifdef JPH_ENABLE_ASSERTS
        bool JoltAssert(const char* expression, const char* message, const char* file, JPH::uint line)
        {
            Log::Error("Physics", std::string("assert: ") + expression + (message ? std::string(" (") + message + ")" : "") + " at " + file + ":" + std::to_string(line));
            return false;                                        // (no breakpoint: the log says it)
        }
#endif

        struct Jolt
        {
            Jolt()
            {
                JPH::RegisterDefaultAllocator();
                JPH::Trace = JoltTrace;
                JPH_IF_ENABLE_ASSERTS(JPH::AssertFailed = JoltAssert;)
                JPH::Factory::sInstance = new JPH::Factory();
                JPH::RegisterTypes();
            }
            // Never taken down: shapes may be let go of by statics that end later than this one would.
        };

        bool Finite(const XMFLOAT3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

        PhysicsShapePtr Wrap(const JPH::ShapeSettings::ShapeResult& result, const char* what)
        {
            if (result.IsValid()) return std::make_shared<const PhysicsShape>(result.Get().GetPtr());
            Log::Warning("Physics", std::string("no ") + what + " could be made: " + (result.HasError() ? result.GetError().c_str() : "?"));
            return nullptr;
        }

        PhysicsShapePtr At(const JPH::Shape* shape, const XMFLOAT3& centre, const JPH::Quat& turn = JPH::Quat::sIdentity())
        {
            const JPH::RefConst<JPH::Shape> held = shape;
            if (centre.x == 0.0f && centre.y == 0.0f && centre.z == 0.0f && turn == JPH::Quat::sIdentity()) return std::make_shared<const PhysicsShape>(held.GetPtr());
            return std::make_shared<const PhysicsShape>(new JPH::RotatedTranslatedShape(ToJolt(centre), turn, held.GetPtr()));
        }

        constexpr float kSmallest = 1e-3f;                       // metres: nothing is thinner
    }

    void StartJolt() { static const Jolt* jolt = new Jolt(); (void)jolt; }

    namespace PhysicsShapes
    {
        PhysicsShapePtr Box(const XMFLOAT3& halfSize, const XMFLOAT3& centre)
        {
            if (!Finite(halfSize) || !Finite(centre)) return nullptr;
            StartJolt();
            const JPH::Vec3 half(std::max(std::fabs(halfSize.x), kSmallest), std::max(std::fabs(halfSize.y), kSmallest), std::max(std::fabs(halfSize.z), kSmallest));
            return At(new JPH::BoxShape(half, std::min(JPH::cDefaultConvexRadius, half.ReduceMin() * 0.5f)), centre);
        }

        PhysicsShapePtr Sphere(float radius, const XMFLOAT3& centre)
        {
            if (!std::isfinite(radius) || !Finite(centre)) return nullptr;
            StartJolt();
            return At(new JPH::SphereShape(std::max(std::fabs(radius), kSmallest)), centre);
        }

        PhysicsShapePtr Capsule(float radius, float height, const XMFLOAT3& centre, int axis)
        {
            if (!std::isfinite(radius) || !std::isfinite(height) || !Finite(centre)) return nullptr;
            StartJolt();
            radius = std::max(std::fabs(radius), kSmallest);
            const float half = std::fabs(height) * 0.5f - radius;
            if (half <= kSmallest) return Sphere(radius, centre);
            const JPH::Quat turn = axis == 0 ? JPH::Quat::sRotation(JPH::Vec3::sAxisZ(), 0.5f * JPH::JPH_PI)
                                 : axis == 2 ? JPH::Quat::sRotation(JPH::Vec3::sAxisX(), 0.5f * JPH::JPH_PI) : JPH::Quat::sIdentity();
            return At(new JPH::CapsuleShape(half, radius), centre, turn);
        }

        PhysicsShapePtr Scaled(const PhysicsShapePtr& shape, const XMFLOAT3& scale)
        {
            if (!shape || !Finite(scale)) return nullptr;
            if (scale.x == 1.0f && scale.y == 1.0f && scale.z == 1.0f) return shape;
            const JPH::Vec3 wanted = shape->shape->MakeScaleValid(ToJolt(scale));
            const JPH::ShapeSettings::ShapeResult made = shape->shape->ScaleShape(wanted);
            return made.HasError() ? nullptr : std::make_shared<const PhysicsShape>(made.Get().GetPtr());
        }

        namespace
        {
            // A heavy model's points, of which a wrap needs few: seen from their middle, only the furthest in each of 55'000 directions. What
            // is left out lies within a hair (a hundredth of its distance at the very most) of what is kept.
            std::vector<XMFLOAT3> Outermost(const std::vector<XMFLOAT3>& points)
            {
                XMFLOAT3 lo{ FLT_MAX, FLT_MAX, FLT_MAX }, hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
                for (const XMFLOAT3& p : points)
                    if (Finite(p))
                    {
                        lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
                        hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
                    }
                const float middle[3] = { (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };
                const float half[3] = { std::max((hi.x - lo.x) * 0.5f, 1e-9f), std::max((hi.y - lo.y) * 0.5f, 1e-9f), std::max((hi.z - lo.z) * 0.5f, 1e-9f) };
                constexpr int kSide = 96;
                struct Kept { float distance = -1.0f; uint32_t point = 0; };
                std::vector<Kept> kept(6 * kSide * kSide);
                for (size_t i = 0; i < points.size(); ++i)
                {
                    if (!Finite(points[i])) continue;
                    // (measured in the box's own size, so that a long thin thing has as many directions along it as across)
                    const float v[3] = { (points[i].x - middle[0]) / half[0], (points[i].y - middle[1]) / half[1], (points[i].z - middle[2]) / half[2] };
                    const float a[3] = { std::fabs(v[0]), std::fabs(v[1]), std::fabs(v[2]) };
                    const int face = a[0] >= a[1] && a[0] >= a[2] ? 0 : a[1] >= a[2] ? 1 : 2;
                    if (a[face] <= 0.0f) continue;
                    const auto bin = [&](int axis) { return std::clamp(static_cast<int>((v[axis] / a[face] + 1.0f) * 0.5f * kSide), 0, kSide - 1); };
                    Kept& k = kept[(static_cast<size_t>(face * 2 + (v[face] < 0.0f ? 1 : 0)) * kSide + bin((face + 1) % 3)) * kSide + bin((face + 2) % 3)];
                    if (const float distance = v[0] * v[0] + v[1] * v[1] + v[2] * v[2]; distance > k.distance) k = { distance, static_cast<uint32_t>(i) };
                }
                std::vector<XMFLOAT3> out;
                for (const Kept& k : kept) if (k.distance >= 0.0f) out.push_back(points[k.point]);
                return out;
            }
        }

        PhysicsShapePtr Hull(const std::vector<XMFLOAT3>& points)
        {
            constexpr size_t kMany = 20'000;
            if (points.size() > kMany)
                if (const std::vector<XMFLOAT3> outer = Outermost(points); outer.size() <= kMany || outer.size() < points.size() / 2) return Hull(outer);
            StartJolt();
            JPH::Array<JPH::Vec3> at;
            at.reserve(points.size());
            JPH::AABox box;
            for (const XMFLOAT3& p : points)
                if (Finite(p)) { at.push_back(ToJolt(p)); box.Encapsulate(at.back()); }
            if (at.size() < 4) return nullptr;
            const float thin = box.GetSize().ReduceMin();
            if (thin < kSmallest) return nullptr;
            return Wrap(JPH::ConvexHullShapeSettings(at, std::min(JPH::cDefaultConvexRadius, thin * 0.05f)).Create(), "hull");
        }

        float HullVolume(const XMFLOAT3* points, size_t count)
        {
            if (count < 4) return 0.0f;
            StartJolt();
            JPH::Array<JPH::Vec3> at;
            at.reserve(count);
            for (size_t i = 0; i < count; ++i) at.push_back(ToJolt(points[i]));
            JPH::ConvexHullBuilder builder(at);
            const char* error = nullptr;
            const JPH::ConvexHullBuilder::EResult result = builder.Initialize(INT_MAX, 1e-3f, error);
            if (result != JPH::ConvexHullBuilder::EResult::Success && result != JPH::ConvexHullBuilder::EResult::MaxVerticesReached) return 0.0f;
            JPH::Vec3 middle;
            float volume = 0.0f;
            builder.GetCenterOfMassAndVolume(middle, volume);
            return volume;
        }

        PhysicsShapePtr Triangles(const std::vector<XMFLOAT3>& corners)
        {
            StartJolt();
            JPH::TriangleList triangles;
            triangles.reserve(corners.size() / 3);
            for (size_t i = 0; i + 2 < corners.size(); i += 3)
                if (Finite(corners[i]) && Finite(corners[i + 1]) && Finite(corners[i + 2]))
                    triangles.push_back(JPH::Triangle(ToJolt(corners[i]), ToJolt(corners[i + 1]), ToJolt(corners[i + 2])));
            if (triangles.empty()) return nullptr;
            return Wrap(JPH::MeshShapeSettings(triangles).Create(), "shape of triangles");
        }

        PhysicsShapePtr Ground(const std::vector<float>& heights, uint32_t columns, uint32_t rows, float spacingX, float spacingZ, const XMFLOAT3& corner)
        {
            if (columns < 2 || rows < 2 || heights.size() < static_cast<size_t>(columns) * rows || !(spacingX > 0.0f) || !(spacingZ > 0.0f) || !Finite(corner)) return nullptr;
            StartJolt();
            // Jolt cuts every square along the other diagonal than our meshes do. A quarter turn swaps the two, so it gets the grid turned
            // (its x is our row, its y our column counted from the far side) and the shape is turned back.
            const uint32_t side = std::max({ columns, rows, 4u });                 // (square, and at least two of its blocks; what is past the ground is no ground)
            std::vector<float> turned(static_cast<size_t>(side) * side, JPH::HeightFieldShapeConstants::cNoCollisionValue);
            float lowest = FLT_MAX, highest = -FLT_MAX;
            for (uint32_t row = 0; row < rows; ++row)
                for (uint32_t column = 0; column < columns; ++column)
                {
                    const float h = heights[static_cast<size_t>(row) * columns + column];
                    if (!std::isfinite(h)) continue;
                    turned[static_cast<size_t>(columns - 1 - column) * side + row] = h;
                    lowest = std::min(lowest, h); highest = std::max(highest, h);
                }
            if (lowest > highest) return nullptr;
            JPH::HeightFieldShapeSettings settings(turned.data(), JPH::Vec3::sZero(), JPH::Vec3(spacingZ, 1.0f, spacingX), side);
            // As exact as it goes: a difference of a millimetre between two tiles makes a rolling ball hop. (Not CalculateBitsPerSampleForError:
            // with an odd number of heights along a side, which our tiles have, it reads a row past the end.)
            settings.mBitsPerSample = JPH::HeightFieldShapeConstants::cMaxBitsPerSample;
            const JPH::ShapeSettings::ShapeResult grid = settings.Create();
            if (!grid.IsValid()) return Wrap(grid, "ground");
            // x -> +Z, z -> -X
            const JPH::Quat back = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), -0.5f * JPH::JPH_PI);
            const JPH::Vec3 origin(corner.x + static_cast<float>(columns - 1) * spacingX, corner.y, corner.z);
            return std::make_shared<const PhysicsShape>(new JPH::RotatedTranslatedShape(origin, back, grid.Get()));
        }

        PhysicsShapePtr Together(const std::vector<Part>& parts)
        {
            StartJolt();
            JPH::StaticCompoundShapeSettings all;
            for (const Part& part : parts)
                if (part.shape && Finite(part.position)) all.AddShape(ToJolt(part.position), ToJolt(part.rotation), part.shape->shape);
            return all.mSubShapes.empty() ? nullptr : Wrap(all.Create(), "shape of several");
        }

        float Reach(const PhysicsShape& shape)
        {
            const JPH::AABox box = shape.shape->GetLocalBounds();              // (about its middle)
            const JPH::Vec3 middle = shape.shape->GetCenterOfMass();
            return JPH::Vec3::sMax((middle + box.mMin).Abs(), (middle + box.mMax).Abs()).Length();
        }

        void Bounds(const PhysicsShape& shape, XMFLOAT3& low, XMFLOAT3& high)
        {
            const JPH::AABox box = shape.shape->GetLocalBounds();
            const JPH::Vec3 middle = shape.shape->GetCenterOfMass(), lo = middle + box.mMin, hi = middle + box.mMax;
            low = { lo.GetX(), lo.GetY(), lo.GetZ() };
            high = { hi.GetX(), hi.GetY(), hi.GetZ() };
        }

        Cost CostOf(const PhysicsShape& shape)
        {
            JPH::Shape::VisitedShapes seen;
            const JPH::Shape::Stats all = shape.shape->GetStatsRecursive(seen);
            Cost cost{ all.mSizeBytes, all.mNumTriangles, 0 };
            const std::function<void(const JPH::Shape*)> count = [&](const JPH::Shape* s)
            {
                if (s->GetType() == JPH::EShapeType::Compound) for (const JPH::CompoundShape::SubShape& part : static_cast<const JPH::CompoundShape*>(s)->GetSubShapes()) count(part.mShape);
                else if (s->GetType() == JPH::EShapeType::Decorated) count(static_cast<const JPH::DecoratedShape*>(s)->GetInnerShape());
                else if (s->GetType() == JPH::EShapeType::Convex) ++cost.pieces;
            };
            count(shape.shape);
            if (cost.pieces > 0) return cost;
            // its triangles, by the cubic metre their middles are in
            JPH::Shape::GetTrianglesContext walk;
            shape.shape->GetTrianglesStart(walk, JPH::AABox::sBiggest(), shape.shape->GetCenterOfMass(), JPH::Quat::sIdentity(), JPH::Vec3::sOne());
            constexpr int kAtOnce = 256;
            std::vector<JPH::Float3> batch(kAtOnce * 3);
            std::unordered_map<uint64_t, size_t> metres;
            const JPH::Vec3 lowest = shape.shape->GetCenterOfMass() + shape.shape->GetLocalBounds().mMin;
            for (int found; (found = shape.shape->GetTrianglesNext(walk, kAtOnce, batch.data())) > 0;)
                for (int t = 0; t < found; ++t)
                {
                    const JPH::Vec3 middle = (JPH::Vec3(batch[t * 3]) + JPH::Vec3(batch[t * 3 + 1]) + JPH::Vec3(batch[t * 3 + 2])) / 3.0f - lowest;
                    const auto part = [](float v) { return static_cast<uint64_t>(std::max(v, 0.0f)) & 0x1FFFFF; };
                    cost.crowd = std::max(cost.crowd, ++metres[part(middle.GetX()) | part(middle.GetY()) << 21 | part(middle.GetZ()) << 42]);
                }
            return cost;
        }

        bool Touch(const PhysicsShape& a, const XMFLOAT3& positionA, const DirectX::XMFLOAT4& rotationA, const PhysicsShape& b, const XMFLOAT3& positionB, const DirectX::XMFLOAT4& rotationB)
        {
            if (!Finite(positionA) || !Finite(positionB)) return false;
            const auto stands = [](const PhysicsShape& s, const XMFLOAT3& position, const DirectX::XMFLOAT4& rotation)
            {
                return JPH::Mat44::sRotationTranslation(ToJolt(rotation), ToJolt(position)).PreTranslated(s.shape->GetCenterOfMass());
            };
            const JPH::Mat44 atA = stands(a, positionA, rotationA), atB = stands(b, positionB, rotationB);
            const JPH::Vec3 one = JPH::Vec3::sOne();
            if (!a.shape->GetWorldSpaceBounds(atA, one).Overlaps(b.shape->GetWorldSpaceBounds(atB, one))) return false;
            JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> hit;
            JPH::CollisionDispatch::sCollideShapeVsShape(a.shape, b.shape, one, one, atA, atB, JPH::SubShapeIDCreator(), JPH::SubShapeIDCreator(), JPH::CollideShapeSettings(), hit);
            return hit.HadHit();
        }

        std::vector<XMFLOAT3> Lines(const PhysicsShape& shape)
        {
            if (shape.shape->GetSubType() == JPH::EShapeSubType::StaticCompound)      // several in one: each by itself
            {
                const auto* all = static_cast<const JPH::StaticCompoundShape*>(shape.shape.GetPtr());
                std::vector<XMFLOAT3> lines;
                for (const JPH::CompoundShape::SubShape& part : all->GetSubShapes())
                {
                    const JPH::Mat44 to = JPH::Mat44::sRotationTranslation(part.GetRotation(), all->GetCenterOfMass() + part.GetPositionCOM())
                                              .PreTranslated(-part.mShape->GetCenterOfMass());
                    for (const XMFLOAT3& p : Lines(PhysicsShape(part.mShape.GetPtr())))
                    {
                        const JPH::Vec3 at = to * ToJolt(p);
                        lines.push_back({ at.GetX(), at.GetY(), at.GetZ() });
                    }
                }
                return lines;
            }
            JPH::Shape::GetTrianglesContext walk;
            shape.shape->GetTrianglesStart(walk, JPH::AABox::sBiggest(), shape.shape->GetCenterOfMass(), JPH::Quat::sIdentity(), JPH::Vec3::sOne());
            constexpr int kAtOnce = 256;
            static_assert(kAtOnce >= JPH::Shape::cGetTrianglesMinTrianglesRequested);
            std::vector<JPH::Float3> batch(kAtOnce * 3);
            struct Edge { uint32_t a, b; JPH::Vec3 normal; float flat; bool shared; };      // flat: 1 = divides a flat face, less = a bend
            std::vector<XMFLOAT3> points;
            std::unordered_map<uint64_t, uint32_t> known;                // a place -> its point
            std::unordered_map<uint64_t, size_t> places;                 // two points -> their edge
            std::vector<Edge> edges;
            std::vector<uint32_t> corners;                               // of the triangles, three by three
            const JPH::AABox box = shape.shape->GetLocalBounds();
            const float grain = std::max(box.GetSize().ReduceMax() * 2e-6f, 1e-6f);
            const JPH::Vec3 lowest = box.mMin + shape.shape->GetCenterOfMass();
            const auto point = [&](const JPH::Float3& p)
            {
                const auto part = [&](float v, float from) { return static_cast<uint64_t>(std::max(0.0f, std::round((v - from) / grain))) & 0x1FFFFF; };
                const uint64_t place = part(p.x, lowest.GetX()) | part(p.y, lowest.GetY()) << 21 | part(p.z, lowest.GetZ()) << 42;
                const auto [found, fresh] = known.try_emplace(place, static_cast<uint32_t>(points.size()));
                if (fresh) points.push_back({ p.x, p.y, p.z });
                return found->second;
            };
            for (int count; (count = shape.shape->GetTrianglesNext(walk, kAtOnce, batch.data())) > 0;)
                for (int t = 0; t < count; ++t)
                {
                    const JPH::Float3* p = &batch[static_cast<size_t>(t) * 3];
                    const JPH::Vec3 a(p[0]), b(p[1]), c(p[2]);
                    const JPH::Vec3 normal = (b - a).Cross(c - a).NormalizedOr(JPH::Vec3::sZero());
                    const uint32_t corner[3] = { point(p[0]), point(p[1]), point(p[2]) };
                    if (corner[0] != corner[1] && corner[1] != corner[2] && corner[2] != corner[0]) corners.insert(corners.end(), corner, corner + 3);
                    for (int k = 0; k < 3; ++k)
                    {
                        const uint32_t from = std::min(corner[k], corner[(k + 1) % 3]), to = std::max(corner[k], corner[(k + 1) % 3]);
                        if (from == to) continue;
                        const auto [found, fresh] = places.try_emplace(static_cast<uint64_t>(from) << 32 | to, edges.size());
                        if (fresh) { edges.push_back({ from, to, normal, -1.0f, false }); continue; }
                        Edge& e = edges[found->second];
                        e.flat = e.shared ? -1.0f : e.normal.Dot(normal);         // (a third triangle there: an edge after all)
                        e.shared = true;
                    }
                }
            constexpr size_t kMost = 6'000;                                    // more only paint the whole thing over
            float limit = 0.0f;
            size_t sharp = 0;
            for (const float bend : { 0.9999f, 0.99f, 0.94f, 0.82f, 0.64f })   // 1, 8, 20, 35, 50 degrees
            {
                const size_t count = static_cast<size_t>(std::count_if(edges.begin(), edges.end(), [&](const Edge& e) { return e.flat <= bend; }));
                if (sharp > 0 && count < kMost / 6) break;                     // (a smooth thing has no sharp edges to go by)
                limit = bend;
                sharp = count;
                if (sharp <= kMost) break;
            }
            std::vector<XMFLOAT3> lines;
            if (sharp > kMost)
            {
                // Still too many (a scanned or generated model is rough all over). Some of them would be loose scraps: a coarser net of the
                // same shape shows it whole.
                std::vector<uint32_t> net(corners.size());
                size_t count = meshopt_simplify(net.data(), corners.data(), corners.size(), &points[0].x, points.size(), sizeof(XMFLOAT3), kMost * 2, 0.03f, 0, nullptr);
                if (count > kMost * 3)
                    count = meshopt_simplifySloppy(net.data(), corners.data(), corners.size(), &points[0].x, points.size(), sizeof(XMFLOAT3), nullptr, kMost * 2, FLT_MAX, nullptr);
                std::unordered_set<uint64_t> drawn;
                for (size_t i = 0; i + 2 < count; i += 3)
                    for (size_t k = 0; k < 3; ++k)
                    {
                        const uint32_t a = net[i + k], b = net[i + (k + 1) % 3];
                        if (a != b && drawn.insert(static_cast<uint64_t>(std::min(a, b)) << 32 | std::max(a, b)).second) { lines.push_back(points[a]); lines.push_back(points[b]); }
                    }
                if (!lines.empty()) return lines;
            }
            lines.reserve(sharp * 2);
            for (const Edge& e : edges)
                if (e.flat <= limit) { lines.push_back(points[e.a]); lines.push_back(points[e.b]); }
            return lines;
        }
    }
}
