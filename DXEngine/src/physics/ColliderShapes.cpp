#include "dxpch.h"
#include "ColliderShapes.h"
#include "ConvexPieces.h"
#include "core/Log.h"
#include "physics/RigidBodies.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshBvh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/mesh/SkinnedMeshBounds.h"
#include "scene/AnimationSystem.h"
#include "scene/animation/AnimationPose.h"
#include "scene/rock/RockComponent.h"
#include "scene/terrain/CliffsComponent.h"
#include "scene/terrain/Heightfield.h"
#include <meshoptimizer.h>
#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstring>

namespace DXEngine
{
    using namespace DirectX;

    namespace ColliderShapes
    {
        namespace
        {
            void Gather(Scene& scene, Entity e, const XMMATRIX& fromWorld, std::vector<Piece>& pieces)
            {
                const TransformComponent* t = e.TryGet<TransformComponent>();
                if (t && HasSolidMesh(e))
                {
                    Piece piece{ e.Get<MeshRendererComponent>().mesh->GetResource(), {}, e };
                    XMStoreFloat4x4(&piece.to, XMMatrixMultiply(t->World(), fromWorld));
                    pieces.push_back(std::move(piece));
                }
                for (Entity child = scene.FirstChild(e); child.IsValid(); child = scene.NextSibling(child))
                    if (!child.Has<ColliderComponent>()) Gather(scene, child, fromWorld, pieces);
            }

            // a mirrored piece's triangles are turned round, so that their fronts stay fronts
            std::vector<XMFLOAT3> CornersOf(const std::vector<Piece>& pieces)
            {
                std::vector<XMFLOAT3> corners;
                for (const Piece& piece : pieces)
                {
                    const std::vector<MeshBvh::Triangle> triangles = MeshBvh::Gather(*piece.mesh);
                    const XMMATRIX to = XMLoadFloat4x4(&piece.to);
                    const bool mirrored = XMVectorGetX(XMMatrixDeterminant(to)) < 0.0f;
                    size_t at = corners.size();
                    corners.resize(at + triangles.size() * 3);
                    for (const MeshBvh::Triangle& t : triangles)
                    {
                        XMStoreFloat3(&corners[at], XMVector3TransformCoord(XMLoadFloat3(&t.a), to));
                        XMStoreFloat3(&corners[at + (mirrored ? 2 : 1)], XMVector3TransformCoord(XMLoadFloat3(&t.b), to));
                        XMStoreFloat3(&corners[at + (mirrored ? 1 : 2)], XMVector3TransformCoord(XMLoadFloat3(&t.c), to));
                        at += 3;
                    }
                }
                return corners;
            }

            // The corners of the box round a mesh that is drawn with bones, standing at rest: its vertices alone can be of any size
            // and in any place (see SkinnedBounds). False when it is drawn as it is.
            bool AtRest(Scene& scene, const Piece& piece, const XMMATRIX& fromWorld, std::vector<XMFLOAT3>& corners)
            {
                if (!piece.entity.Has<SkinnedMeshComponent>()) return false;
                Entity owner = scene.Wrap(AnimationSystem::FindAnimatorEntity(scene, piece.entity.Id()));
                const AnimatorComponent* animator = owner.IsValid() ? owner.TryGet<AnimatorComponent>() : nullptr;
                const TransformComponent* t = owner.IsValid() ? owner.TryGet<TransformComponent>() : nullptr;
                if (!animator || !animator->skeleton || !t) return false;
                DXEngine::Pose rest;
                std::vector<std::vector<XMFLOAT4X4>> poses(1);
                AnimationPose::BindPose(*animator->skeleton, rest);
                AnimationPose::ToSkinMatrices(*animator->skeleton, rest, poses[0]);
                const SkinnedBounds::Box box = SkinnedBounds::Of(*piece.mesh, poses, 0.0f);
                if (!box.valid()) return false;
                const XMMATRIX to = XMMatrixMultiply(t->World(), fromWorld);
                for (int i = 0; i < 8; ++i)
                {
                    const XMFLOAT3 corner{ i & 1 ? box.max.x : box.min.x, i & 2 ? box.max.y : box.min.y, i & 4 ? box.max.z : box.min.z };
                    XMStoreFloat3(&corners.emplace_back(), XMVector3TransformCoord(XMLoadFloat3(&corner), to));
                }
                return true;
            }

            bool BoxAround(const std::vector<XMFLOAT3>& points, XMFLOAT3& lowest, XMFLOAT3& highest)
            {
                XMVECTOR lo = XMVectorReplicate(FLT_MAX), hi = XMVectorReplicate(-FLT_MAX);
                for (const XMFLOAT3& p : points) { lo = XMVectorMin(lo, XMLoadFloat3(&p)); hi = XMVectorMax(hi, XMLoadFloat3(&p)); }
                XMStoreFloat3(&lowest, lo); XMStoreFloat3(&highest, hi);
                return !points.empty();
            }

            // One tight wrap; round something too flat for that, a thin box.
            PhysicsShapePtr WrapOf(const std::vector<XMFLOAT3>& points)
            {
                if (PhysicsShapePtr hull = PhysicsShapes::Hull(points)) return hull;
                XMFLOAT3 lowest, highest;
                BoxAround(points, lowest, highest);
                return PhysicsShapes::Box({ (highest.x - lowest.x) * 0.5f, (highest.y - lowest.y) * 0.5f, (highest.z - lowest.z) * 0.5f },
                                          { (highest.x + lowest.x) * 0.5f, (highest.y + lowest.y) * 0.5f, (highest.z + lowest.z) * 0.5f });
            }

            template<class T> void Put(std::string& key, const T& value) { key.append(reinterpret_cast<const char*>(&value), sizeof value); }

            // The same size and place, worked out from different turns, differ in their last digits: rounded, they are the same again.
            void PutRounded(std::string& key, const XMFLOAT4X4& m)
            {
                float largest = 0.0f;
                for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) largest = std::max(largest, std::fabs(m.m[r][c]));
                const float grain = std::max(largest * 2e-5f, 1e-12f);
                for (int r = 0; r < 3; ++r) for (int c = 0; c < 3; ++c) Put(key, std::llround(m.m[r][c] / grain));
                Put(key, std::llround(std::log(std::max(largest, 1e-12f)) * 1e4f));
                for (int c = 0; c < 3; ++c) Put(key, std::llround(m.m[3][c] * 1e3f));
            }
        }

        bool OfTheModel(ColliderShape shape) { return shape == ColliderShape::Hull || shape == ColliderShape::Pieces || shape == ColliderShape::Triangles; }

        bool HasSolidMesh(Entity e)
        {
            const MeshRendererComponent* r = e.TryGet<MeshRendererComponent>();
            return r && r->mesh && r->mesh->GetResource() && !e.Has<TerrainComponent>() && !e.Has<SkyboxComponent>()
                && !e.Has<WaterComponent>() && !e.Has<RiverComponent>() && !e.Has<LakeComponent>() && !e.Has<SeaComponent>();
        }

        bool PoseOf(const XMFLOAT4X4& world, Pose& pose)
        {
            const XMMATRIX w = XMLoadFloat4x4(&world);
            XMVECTOR scale, turn, position;
            if (!XMMatrixDecompose(&scale, &turn, &position, w)) return false;
            if (std::fabs(XMVectorGetX(XMMatrixDeterminant(w))) < 1e-15f) return false;
            turn = XMQuaternionNormalize(turn);
            XMStoreFloat3(&pose.position, position);
            XMStoreFloat4(&pose.rotation, turn);
            const XMMATRIX unplace = XMMatrixMultiply(XMMatrixTranslationFromVector(XMVectorNegate(position)), XMMatrixRotationQuaternion(XMQuaternionConjugate(turn)));
            XMStoreFloat4x4(&pose.toBody, XMMatrixMultiply(w, unplace));
            return true;
        }

        ColliderShape Resolve(Entity entity, ColliderShape shape)
        {
            if (shape != ColliderShape::Automatic && shape != ColliderShape::Triangles) return shape;
            if (shape == ColliderShape::Automatic && entity.Has<RockComponent>()) return ColliderShape::Hull;
            return RigidBodies::Over(*entity.GetScene(), entity).IsValid() ? ColliderShape::Pieces : ColliderShape::Triangles;
        }

        std::vector<Piece> PiecesOf(Scene& scene, Entity entity)
        {
            std::vector<Piece> pieces;
            const TransformComponent* t = entity.TryGet<TransformComponent>();
            if (!t) return pieces;
            XMVECTOR determinant;
            const XMMATRIX fromWorld = XMMatrixInverse(&determinant, t->World());
            if (std::fabs(XMVectorGetX(determinant)) < 1e-15f) return pieces;
            Gather(scene, entity, fromWorld, pieces);
            return pieces;
        }

        Plan PlanFor(Scene& scene, Entity entity, const ColliderComponent& collider, const Pose& pose)
        {
            Plan plan{ collider, pose.toBody, {} };
            plan.collider.shape = Resolve(entity, collider.shape);
            if (!OfTheModel(plan.collider.shape)) return plan;
            plan.pieces = PiecesOf(scene, entity);
            for (Piece& piece : plan.pieces)
                XMStoreFloat4x4(&piece.to, XMMatrixMultiply(XMLoadFloat4x4(&piece.to), XMLoadFloat4x4(&pose.toBody)));
            return plan;
        }

        std::string Plan::Key() const
        {
            std::string key;
            Put(key, collider.shape);
            if (collider.shape == ColliderShape::Pieces) Put(key, collider.mostPieces);
            if (collider.shape == ColliderShape::Triangles) Put(key, collider.tolerance);
            if (OfTheModel(collider.shape))
            {
                for (const Piece& piece : pieces) { Put(key, piece.mesh.get()); Put(key, piece.mesh->GetDataVersion()); PutRounded(key, piece.to); }
                return key;
            }
            Put(key, collider.offset); Put(key, collider.size); Put(key, collider.radius); Put(key, collider.height); Put(key, collider.axis);
            PutRounded(key, toBody);
            return key;
        }

        std::vector<XMFLOAT3> Simplified(const std::vector<XMFLOAT3>& corners, float tolerance)
        {
            XMFLOAT3 lowest, highest;
            const size_t count = corners.size() / 3 * 3;
            if (count == 0 || !(tolerance > 0.0f) || !BoxAround(corners, lowest, highest)) return corners;
            const float size = std::max({ highest.x - lowest.x, highest.y - lowest.y, highest.z - lowest.z });
            if (!std::isfinite(size) || size <= 0.0f) return corners;
            // the same place is the same corner, whatever is drawn there (a model has many for one place: a seam in its texture)
            std::vector<unsigned int> corner(count), kept(count);
            const size_t places = meshopt_generateVertexRemap(corner.data(), nullptr, count, corners.data(), count, sizeof(XMFLOAT3));
            std::vector<XMFLOAT3> at(places);
            meshopt_remapVertexBuffer(at.data(), corners.data(), count, sizeof(XMFLOAT3), corner.data());
            const size_t left = meshopt_simplify(kept.data(), corner.data(), count, &at[0].x, places, sizeof(XMFLOAT3), 0, std::min(tolerance, size * 0.01f),
                                                 meshopt_SimplifyErrorAbsolute, nullptr);
            if (left == 0 || left >= count) return corners;
            std::vector<XMFLOAT3> out(left);
            for (size_t i = 0; i < left; ++i) out[i] = at[kept[i]];
            return out;
        }

        std::vector<XMFLOAT3> Corners(const Plan& plan) { return CornersOf(plan.pieces); }

        Sized SizedOf(const ColliderComponent& c, const XMFLOAT4X4& to)
        {
            const XMMATRIX toBody = XMLoadFloat4x4(&to);
            const float sx = XMVectorGetX(XMVector3Length(toBody.r[0])), sy = XMVectorGetX(XMVector3Length(toBody.r[1])), sz = XMVectorGetX(XMVector3Length(toBody.r[2]));
            Sized s;
            XMStoreFloat3(&s.centre, XMVector3TransformCoord(XMLoadFloat3(&c.offset), toBody));
            s.halfSize = { c.size.x * sx * 0.5f, c.size.y * sy * 0.5f, c.size.z * sz * 0.5f };
            s.axis = std::min<int>(c.axis, 2);
            const float along[3] = { sx, sy, sz };
            s.radius = c.radius * (c.shape == ColliderShape::Sphere ? std::max({ sx, sy, sz }) : std::max(along[(s.axis + 1) % 3], along[(s.axis + 2) % 3]));
            s.height = c.height * along[s.axis];
            return s;
        }

        PhysicsShapePtr Make(const Plan& plan, const std::vector<XMFLOAT3>& corners)
        {
            const ColliderComponent& c = plan.collider;
            const Sized sized = SizedOf(c, plan.toBody);
            switch (c.shape)
            {
            case ColliderShape::Box:     return PhysicsShapes::Box(sized.halfSize, sized.centre);
            case ColliderShape::Sphere:  return PhysicsShapes::Sphere(sized.radius, sized.centre);
            case ColliderShape::Capsule: return PhysicsShapes::Capsule(sized.radius, sized.height, sized.centre, sized.axis);
            default: break;
            }
            if (corners.empty()) return nullptr;
            if (c.shape == ColliderShape::Triangles) return PhysicsShapes::Triangles(c.tolerance > 0.0f ? Simplified(corners, c.tolerance) : corners);
            if (c.shape == ColliderShape::Pieces)
            {
                // more pieces are only of use when smaller hollows are seen, and worth one
                ConvexPieces::Settings how;
                how.mostPieces = std::max<size_t>(c.mostPieces, 1);
                const float finer = std::max(static_cast<float>(how.mostPieces) / 16.0f, 1.0f);
                how.cubes = static_cast<size_t>(static_cast<float>(how.cubes) * finer);
                how.air /= finer;
                std::vector<PhysicsShapes::Part> wraps;
                for (const std::vector<XMFLOAT3>& piece : ConvexPieces::Split(corners, how))
                    if (PhysicsShapePtr wrap = WrapOf(piece)) wraps.push_back({ std::move(wrap) });
                if (wraps.size() == 1) return wraps.front().shape;
                if (PhysicsShapePtr all = wraps.empty() ? nullptr : PhysicsShapes::Together(wraps)) return all;
            }
            return WrapOf(corners);
        }

        bool Fit(Scene& scene, Entity entity, ColliderComponent& collider)
        {
            XMFLOAT3 lowest, highest;
            const std::vector<Piece> pieces = PiecesOf(scene, entity);
            if (pieces.empty()) return false;
            const XMMATRIX fromWorld = XMMatrixInverse(nullptr, entity.Get<TransformComponent>().World());
            std::vector<XMFLOAT3> corners;
            for (const Piece& piece : pieces)
                if (!AtRest(scene, piece, fromWorld, corners))
                    for (const XMFLOAT3& corner : CornersOf({ piece })) corners.push_back(corner);
            if (!BoxAround(corners, lowest, highest)) return false;
            collider.offset = { (highest.x + lowest.x) * 0.5f, (highest.y + lowest.y) * 0.5f, (highest.z + lowest.z) * 0.5f };
            collider.size = { highest.x - lowest.x, highest.y - lowest.y, highest.z - lowest.z };
            const XMMATRIX world = entity.Get<TransformComponent>().World();
            const float* size = &collider.size.x;
            float metres[3], upright[3];
            int up = 1, longest = 1;
            for (int i = 0; i < 3; ++i)
            {
                const float scale = XMVectorGetX(XMVector3Length(world.r[i]));
                metres[i] = size[i] * scale;
                upright[i] = std::fabs(XMVectorGetY(world.r[i])) / std::max(scale, 1e-12f);
            }
            for (const int i : { 0, 2 })
            {
                if (upright[i] > upright[up] + 1e-3f) up = i;
                if (metres[i] > metres[longest]) longest = i;
            }
            const int axis = metres[longest] > metres[up] * 1.5f ? longest : up;
            collider.axis = static_cast<uint8_t>(axis);
            collider.height = size[axis];
            collider.radius = collider.shape == ColliderShape::Sphere ? std::max({ collider.size.x, collider.size.y, collider.size.z }) * 0.5f
                                                                      : std::max(size[(axis + 1) % 3], size[(axis + 2) % 3]) * 0.5f;
            return true;
        }

        PhysicsShapePtr GroundTile(const Heightfield& ground, uint32_t tileX, uint32_t tileZ, const XMFLOAT4X4& toBody)
        {
            const uint32_t column0 = tileX * Heightfield::kTile, row0 = tileZ * Heightfield::kTile;
            if (column0 + 1 >= ground.Columns() || row0 + 1 >= ground.Rows()) return nullptr;
            const uint32_t columns = std::min(Heightfield::kTile + 1, ground.Columns() - column0), rows = std::min(Heightfield::kTile + 1, ground.Rows() - row0);
            std::vector<float> heights(static_cast<size_t>(columns) * rows);
            ground.CopyRect(column0, row0, columns, rows, heights.data());
            const float spacing = ground.Spacing();
            const float x0 = column0 * spacing - ground.Width() * 0.5f, z0 = row0 * spacing - ground.Depth() * 0.5f;

            // the quick shape: whole, and only made larger along its axes
            const XMFLOAT4X4& m = toBody;
            const float skew = std::fabs(m._12) + std::fabs(m._13) + std::fabs(m._21) + std::fabs(m._23) + std::fabs(m._31) + std::fabs(m._32);
            const bool plain = skew < 1e-4f * (std::fabs(m._11) + std::fabs(m._22) + std::fabs(m._33)) && m._11 > 0.0f && m._22 > 0.0f && m._33 > 0.0f;
            const bool holes = ground.HoleCount() > 0 && ground.HasHolesIn(column0, row0, column0 + columns - 2, row0 + rows - 2);
            if (plain && !holes)
            {
                for (float& h : heights) h *= m._22;
                return PhysicsShapes::Ground(heights, columns, rows, spacing * m._11, spacing * m._33, { x0 * m._11, 0.0f, z0 * m._33 });
            }

            const XMMATRIX to = XMLoadFloat4x4(&toBody);
            const bool mirrored = XMVectorGetX(XMMatrixDeterminant(to)) < 0.0f;
            const auto corner = [&](uint32_t c, uint32_t r)
            {
                XMFLOAT3 p;
                XMStoreFloat3(&p, XMVector3TransformCoord(XMVectorSet(x0 + c * spacing, heights[static_cast<size_t>(r) * columns + c], z0 + r * spacing, 1.0f), to));
                return p;
            };
            std::vector<XMFLOAT3> corners;
            corners.reserve(static_cast<size_t>(columns - 1) * (rows - 1) * 6);
            const auto triangle = [&](const XMFLOAT3& a, const XMFLOAT3& b, const XMFLOAT3& c)
            {
                corners.push_back(a); corners.push_back(mirrored ? c : b); corners.push_back(mirrored ? b : c);
            };
            for (uint32_t r = 0; r + 1 < rows; ++r)
                for (uint32_t c = 0; c + 1 < columns; ++c)
                {
                    if (holes && ground.IsHole(column0 + c, row0 + r)) continue;
                    // the two triangles MeshResource::CreateTerrainChunk draws
                    const XMFLOAT3 topRight = corner(c + 1, r), bottomLeft = corner(c, r + 1);
                    triangle(corner(c, r), bottomLeft, topRight);
                    triangle(topRight, bottomLeft, corner(c + 1, r + 1));
                }
            return corners.empty() ? nullptr : PhysicsShapes::Triangles(corners);
        }

        PhysicsShapePtr CliffPiece(const CliffTile& piece, const XMFLOAT4X4& toBody)
        {
            constexpr float kOff = 0.06f;                    // metres the triangles may lie from the drawn ones
            const MeshResource& mesh = *piece.resource;
            const IndexRange range = mesh.GetIndexRange(0, 0);
            const XMMATRIX to = XMLoadFloat4x4(&toBody);
            const bool mirrored = XMVectorGetX(XMMatrixDeterminant(to)) < 0.0f;
            const VertexData& vertices = *mesh.GetVertexData();
            const IndexData& indices = *mesh.GetIndexData();
            std::vector<XMFLOAT3> corners(range.count);
            for (uint32_t i = 0; i < range.count; ++i)
            {
                const uint32_t turned = mirrored && i % 3 ? i - i % 3 + (3 - i % 3) : i;
                const XMFLOAT3 p = vertices.GetAttribute<XMFLOAT3>(indices.GetIndex(range.start + turned), RHI::VertexAttributeType::Position);
                XMStoreFloat3(&corners[i], XMVector3TransformCoord(XMLoadFloat3(&p), to));
            }
            return corners.empty() ? nullptr : PhysicsShapes::Triangles(Simplified(corners, kOff));
        }
    }
}
