#include "dxpch.h"
#include "JoltCommon.h"
#include "core/Log.h"
#include <Jolt/Core/Factory.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/ConvexHullShape.h>
#include <Jolt/Physics/Collision/Shape/HeightFieldShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/RotatedTranslatedShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/RegisterTypes.h>
#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>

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

        PhysicsShapePtr At(const JPH::Shape* shape, const XMFLOAT3& centre)
        {
            const JPH::RefConst<JPH::Shape> held = shape;
            if (centre.x == 0.0f && centre.y == 0.0f && centre.z == 0.0f) return std::make_shared<const PhysicsShape>(held.GetPtr());
            return std::make_shared<const PhysicsShape>(new JPH::RotatedTranslatedShape(ToJolt(centre), JPH::Quat::sIdentity(), held.GetPtr()));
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

        PhysicsShapePtr Capsule(float radius, float height, const XMFLOAT3& centre)
        {
            if (!std::isfinite(radius) || !std::isfinite(height) || !Finite(centre)) return nullptr;
            StartJolt();
            radius = std::max(std::fabs(radius), kSmallest);
            const float half = std::fabs(height) * 0.5f - radius;
            return half > kSmallest ? At(new JPH::CapsuleShape(half, radius), centre) : Sphere(radius, centre);
        }

        PhysicsShapePtr Hull(const std::vector<XMFLOAT3>& points)
        {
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
            settings.mBitsPerSample = settings.CalculateBitsPerSampleForError(0.001f);
            const JPH::ShapeSettings::ShapeResult grid = settings.Create();
            if (!grid.IsValid()) return Wrap(grid, "ground");
            // x -> +Z, z -> -X
            const JPH::Quat back = JPH::Quat::sRotation(JPH::Vec3::sAxisY(), -0.5f * JPH::JPH_PI);
            const JPH::Vec3 origin(corner.x + static_cast<float>(columns - 1) * spacingX, corner.y, corner.z);
            return std::make_shared<const PhysicsShape>(new JPH::RotatedTranslatedShape(origin, back, grid.Get()));
        }
    }
}
