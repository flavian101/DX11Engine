#include "dxpch.h"
#include "assets/AssetNames.h"
#include "scene/foliage/FoliageModels.h"
#include "scene/foliage/FoliageComponent.h"
#include "assets/model/ModelAsset.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kTau = 6.28318531f;

        // Loose triangles, each with its own three corners: flat faces, the look of low-poly scenery.
        struct Builder
        {
            struct Corner { XMFLOAT3 position, normal; XMFLOAT2 uv; };
            std::vector<Corner> corners;

            void Add(XMVECTOR a, XMVECTOR b, XMVECTOR c, XMVECTOR normal)
            {
                for (const XMVECTOR p : { a, b, c })
                {
                    Corner corner;
                    XMStoreFloat3(&corner.position, p);
                    XMStoreFloat3(&corner.normal, normal);
                    corner.uv = { corner.position.x, corner.position.z };
                    corners.push_back(corner);
                }
            }

            // A face of a solid: turned so that it faces away from 'inside' (front faces have cross(b - a, c - a) pointing out).
            void Face(XMVECTOR a, XMVECTOR b, XMVECTOR c, XMVECTOR inside)
            {
                XMVECTOR n = XMVector3Cross(b - a, c - a);
                if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-12f) return;
                n = XMVector3Normalize(n);
                if (XMVectorGetX(XMVector3Dot(n, (a + b + c) / 3.0f - inside)) < 0.0f) { std::swap(b, c); n = -n; }
                Add(a, b, c, n);
            }

            std::shared_ptr<Mesh> Build(const char* name, const std::shared_ptr<RHI::IGraphicsDevice>& device) const
            {
                auto vertices = std::make_unique<VertexData>(VertexLayout::CreateLit());
                vertices->Resize(corners.size());
                auto indices = std::make_unique<IndexData>(IndexType::UInt32);
                for (uint32_t i = 0; i < corners.size(); ++i)
                {
                    const Corner& c = corners[i];
                    const XMVECTOR n = XMLoadFloat3(&c.normal);
                    const XMVECTOR side = std::fabs(c.normal.x) < 0.9f ? XMVectorSet(1, 0, 0, 0) : XMVectorSet(0, 0, 1, 0);
                    XMFLOAT3 t;
                    XMStoreFloat3(&t, XMVector3Normalize(side - n * XMVector3Dot(n, side)));
                    vertices->SetAttribute(i, RHI::VertexAttributeType::Position, c.position);
                    vertices->SetAttribute(i, RHI::VertexAttributeType::Normal, c.normal);
                    vertices->SetAttribute(i, RHI::VertexAttributeType::Tangent, XMFLOAT4(t.x, t.y, t.z, 1.0f));
                    vertices->SetAttribute(i, RHI::VertexAttributeType::TexCoord0, c.uv);
                }
                for (uint32_t i = 0; i + 2 < corners.size(); i += 3) indices->AddTriangle(i, i + 1, i + 2);

                auto resource = std::make_unique<MeshResource>(name);
                resource->SetVertexData(std::move(vertices));
                resource->SetIndexData(std::move(indices));
                resource->SetTopology(RHI::PrimitiveTopology::TriangleList);
                return std::make_shared<Mesh>(std::move(resource), device);
            }

            float Radius() const
            {
                float r = 0.0f;
                for (const Corner& c : corners)
                    r = std::max(r, c.position.x * c.position.x + c.position.y * c.position.y + c.position.z * c.position.z);
                return std::sqrt(r);
            }
        };

        // the same "random" number for the same input, so shared corners of a lumpy ball stay together
        float Noise(XMVECTOR p, float seed)
        {
            const float v = std::sin(XMVectorGetX(p) * 127.1f + XMVectorGetY(p) * 311.7f + XMVectorGetZ(p) * 74.7f + seed) * 43758.5453f;
            return v - std::floor(v);
        }

        // A ball of triangles (an icosahedron, each face split 'splits' times), every corner pushed in or out: a stone, a clump of leaves.
        void Lump(Builder& out, XMFLOAT3 centre, XMFLOAT3 radii, int splits, float roughness, float seed)
        {
            const float g = 1.6180340f;
            const XMFLOAT3 base[12] = { { -1, g, 0 }, { 1, g, 0 }, { -1, -g, 0 }, { 1, -g, 0 }, { 0, -1, g }, { 0, 1, g },
                                        { 0, -1, -g }, { 0, 1, -g }, { g, 0, -1 }, { g, 0, 1 }, { -g, 0, -1 }, { -g, 0, 1 } };
            const int faces[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 }, { 1, 5, 9 }, { 5, 11, 4 },
                                       { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 }, { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 },
                                       { 3, 8, 9 }, { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };
            const XMVECTOR middle = XMLoadFloat3(&centre), size = XMLoadFloat3(&radii);
            const auto place = [&](XMVECTOR unit)
            {
                const float push = 1.0f + (Noise(unit, seed) - 0.5f) * 2.0f * roughness;
                return middle + unit * size * push;
            };
            const auto split = [&](const auto& self, XMVECTOR a, XMVECTOR b, XMVECTOR c, int depth) -> void
            {
                if (depth == 0) { out.Face(place(a), place(b), place(c), middle); return; }
                const XMVECTOR ab = XMVector3Normalize(a + b), bc = XMVector3Normalize(b + c), ca = XMVector3Normalize(c + a);
                self(self, a, ab, ca, depth - 1);
                self(self, ab, b, bc, depth - 1);
                self(self, ca, bc, c, depth - 1);
                self(self, ab, bc, ca, depth - 1);
            };
            for (const auto& f : faces)
                split(split, XMVector3Normalize(XMLoadFloat3(&base[f[0]])), XMVector3Normalize(XMLoadFloat3(&base[f[1]])),
                      XMVector3Normalize(XMLoadFloat3(&base[f[2]])), splits);
        }

        // A cone (top radius 0) or a tapering post, around the y axis.
        void Cone(Builder& out, float bottom, float top, float bottomRadius, float topRadius, int sides, float turn)
        {
            const XMVECTOR inside = XMVectorSet(0.0f, (bottom + top) * 0.5f, 0.0f, 0.0f);
            const auto ring = [&](int i, float y, float r)
            {
                const float a = turn + kTau * static_cast<float>(i % sides) / static_cast<float>(sides);
                return XMVectorSet(std::cos(a) * r, y, std::sin(a) * r, 0.0f);
            };
            for (int i = 0; i < sides; ++i)
            {
                out.Face(ring(i, bottom, bottomRadius), ring(i + 1, bottom, bottomRadius), ring(i, top, topRadius), inside);
                out.Face(ring(i + 1, bottom, bottomRadius), ring(i + 1, top, topRadius), ring(i, top, topRadius), inside);
                out.Face(XMVectorSet(0.0f, bottom, 0.0f, 0.0f), ring(i + 1, bottom, bottomRadius), ring(i, bottom, bottomRadius), inside);
            }
        }

        // Blades leaning out of one spot. Each is there from both sides and lit as if it faced the sky, like the ground under it:
        // that is what keeps a meadow from flickering dark and light as blades turn their backs to the sun.
        void Tuft(Builder& out, int blades)
        {
            const XMVECTOR up = XMVectorSet(0, 1, 0, 0);
            for (int i = 0; i < blades; ++i)
            {
                const XMVECTOR n = XMVectorSet(static_cast<float>(i), 0.7f, 1.3f, 0.0f);
                const float angle = kTau * (static_cast<float>(i) + Noise(n, 1.0f)) / static_cast<float>(blades);
                const float height = 0.35f + 0.3f * Noise(n, 2.0f), lean = 0.12f + 0.22f * Noise(n, 3.0f);
                const XMVECTOR out2 = XMVectorSet(std::cos(angle), 0, std::sin(angle), 0), side = XMVectorSet(-std::sin(angle), 0, std::cos(angle), 0) * 0.05f;
                const XMVECTOR root = out2 * (0.05f + 0.15f * Noise(n, 4.0f)) - up * 0.04f;
                const XMVECTOR tip = root + out2 * lean + up * height;
                out.Add(root - side, tip, root + side, up);
                out.Add(root + side, tip, root - side, up);
            }
        }

        std::shared_ptr<Material> Colour(const char* name, float r, float g, float b, float roughness)
        {
            auto material = MaterialFactory::CreateLitMaterial(name);
            material->SetDiffuseColor({ r, g, b, 1.0f });
            material->SetRoughness(roughness);
            return material;
        }
    }

    const FoliageModel* FoliageModels::Shape(std::string_view shape) const
    {
        auto found = shapes.find(shape);
        if (found == shapes.end()) found = shapes.find(std::string_view("bush"));
        return found == shapes.end() ? nullptr : found->second.get();
    }

    std::shared_ptr<const FoliageModel> FoliageModelFrom(const ModelAsset& asset, std::string_view shape)
    {
        // where each node stands in the model (parents come before their children)
        std::vector<XMFLOAT4X4> nodes(asset.nodes.size());
        for (size_t i = 0; i < asset.nodes.size(); ++i)
        {
            const ModelNode& n = asset.nodes[i];
            XMMATRIX m = XMMatrixScaling(n.scale.x, n.scale.y, n.scale.z) * XMMatrixRotationQuaternion(XMLoadFloat4(&n.rotation))
                       * XMMatrixTranslation(n.position.x, n.position.y, n.position.z);
            if (n.parent >= 0 && static_cast<size_t>(n.parent) < i) m = m * XMLoadFloat4x4(&nodes[static_cast<size_t>(n.parent)]);
            XMStoreFloat4x4(&nodes[i], m);
        }

        // the parts, and the box round all of them
        auto model = std::make_shared<FoliageModel>();
        std::vector<XMFLOAT3> corners;
        for (size_t i = 0; i < asset.nodes.size(); ++i)
            for (const uint32_t index : asset.nodes[i].meshes)
            {
                if (index >= asset.meshes.size() || asset.meshes[index].skinned || !asset.meshes[index].mesh) continue;
                const std::shared_ptr<Mesh>& mesh = asset.meshes[index].mesh;
                const size_t before = model->parts.size();
                for (size_t sub = 0; sub < mesh->GetDrawnSubmeshCount(); ++sub)
                    if (const std::shared_ptr<Material>& material = mesh->GetMaterial(sub))
                        model->parts.push_back(FoliagePart{ mesh, material, static_cast<uint32_t>(sub), nodes[i], false });
                if (model->parts.size() == before) continue;
                const auto& box = mesh->GetBoundingBox();
                for (int c = 0; c < 8; ++c)
                {
                    XMFLOAT3 p{ c & 1 ? box.max.x : box.min.x, c & 2 ? box.max.y : box.min.y, c & 4 ? box.max.z : box.min.z };
                    XMStoreFloat3(&p, XMVector3TransformCoord(XMLoadFloat3(&p), XMLoadFloat4x4(&nodes[i])));
                    corners.push_back(p);
                }
            }
        if (model->parts.empty()) return nullptr;

        XMFLOAT3 lowest = corners.front(), highest = corners.front();
        for (const XMFLOAT3& p : corners)
        {
            lowest = { std::min(lowest.x, p.x), std::min(lowest.y, p.y), std::min(lowest.z, p.z) };
            highest = { std::max(highest.x, p.x), std::max(highest.y, p.y), std::max(highest.z, p.z) };
        }
        const float tall = std::max(highest.y - lowest.y, 1e-6f);

        // a model in other units (a pine 900 units tall) is brought to the size of the one it replaces
        const float usual = FoliageTypes::UsualHeight(shape);
        model->fitted = tall > usual * 8.0f || tall < usual / 8.0f ? usual / tall : 1.0f;
        model->height = tall * model->fitted;

        const XMMATRIX stand = XMMatrixTranslation(-0.5f * (lowest.x + highest.x), -lowest.y, -0.5f * (lowest.z + highest.z))
                             * XMMatrixScaling(model->fitted, model->fitted, model->fitted);
        XMStoreFloat4x4(&model->stand, stand);
        for (FoliagePart& part : model->parts)
        {
            XMStoreFloat4x4(&part.local, XMLoadFloat4x4(&part.local) * stand);
            const float* m = &part.local._11;
            for (int k = 0; k < 16; ++k)
                if (std::fabs(m[k] - (k % 5 == 0 ? 1.0f : 0.0f)) > 1e-5f) part.moved = true;
        }
        for (const XMFLOAT3& p : corners)
            model->radius = std::max(model->radius, XMVectorGetX(XMVector3Length(XMVector3TransformCoord(XMLoadFloat3(&p), stand))));
        IndexMaterials(*model);
        return model;
    }

    std::shared_ptr<const FoliageModels> CreateFoliageModels(const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        std::map<std::string, std::shared_ptr<FoliageModel>, std::less<>> made;
        const auto add = [&](const char* shape, const Builder& triangles, std::shared_ptr<Material> material)
        {
            std::shared_ptr<FoliageModel>& model = made[shape];
            if (!model) { model = std::make_shared<FoliageModel>(); model->height = FoliageTypes::UsualHeight(shape); }
            model->parts.push_back(FoliagePart{ triangles.Build(shape, device), std::move(material) });
            model->parts.back().mesh->SetSourceName(AssetNames::ShapeName(shape, static_cast<uint32_t>(model->parts.size() - 1)));     // so that an object made of it can be saved
            model->radius = std::max(model->radius, triangles.Radius());
        };

        Builder rock;
        Lump(rock, { 0.0f, 0.25f, 0.0f }, { 0.75f, 0.5f, 0.6f }, 1, 0.28f, 5.0f);
        add("rock", rock, Colour("Foliage rock", 0.22f, 0.21f, 0.19f, 0.95f));

        Builder trunk, needles;
        Cone(trunk, -0.2f, 1.6f, 0.2f, 0.12f, 6, 0.0f);
        Cone(needles, 1.0f, 3.0f, 1.35f, 0.0f, 8, 0.0f);
        Cone(needles, 2.1f, 4.0f, 1.05f, 0.0f, 8, 0.4f);
        Cone(needles, 3.2f, 5.0f, 0.72f, 0.0f, 8, 0.8f);
        add("pine", trunk, Colour("Foliage trunk", 0.10f, 0.055f, 0.03f, 0.95f));
        add("pine", needles, Colour("Foliage needles", 0.025f, 0.09f, 0.035f, 0.9f));

        Builder bush;
        Lump(bush, { 0.0f, 0.35f, 0.0f }, { 0.55f, 0.5f, 0.55f }, 1, 0.3f, 11.0f);
        Lump(bush, { 0.45f, 0.22f, 0.15f }, { 0.35f, 0.32f, 0.35f }, 1, 0.3f, 17.0f);
        Lump(bush, { -0.3f, 0.25f, -0.35f }, { 0.4f, 0.36f, 0.4f }, 1, 0.3f, 23.0f);
        add("bush", bush, Colour("Foliage bush", 0.05f, 0.13f, 0.03f, 0.9f));

        Builder grass;
        Tuft(grass, 14);
        add("grass", grass, Colour("Foliage grass", 0.18f, 0.33f, 0.055f, 0.9f));

        auto models = std::make_shared<FoliageModels>();
        for (auto& [shape, model] : made)
        {
            IndexMaterials(*model);
            models->shapes.emplace(shape, std::move(model));
        }
        return models;
    }
}

namespace DXEngine
{
    void IndexMaterials(FoliageModel& model)
    {
        model.materials.clear();
        for (FoliagePart& part : model.parts)
        {
            const auto at = std::find(model.materials.begin(), model.materials.end(), part.material);
            part.slot = static_cast<uint32_t>(at - model.materials.begin());
            if (at == model.materials.end()) model.materials.push_back(part.material);
        }
    }

    const std::shared_ptr<Material>& FoliageComponent::MaterialOf(size_t i, const FoliagePart& part) const
    {
        if (i < types.size() && part.slot < types[i].materials.size() && types[i].materials[part.slot]) return types[i].materials[part.slot];
        return part.material;
    }
}

namespace DXEngine
{
    const FoliageModel* FoliageComponent::ModelOf(size_t i) const
    {
        if (i >= types.size()) return nullptr;
        if (i < runtime.models.size() && runtime.models[i]) return runtime.models[i].get();
        return runtime.shapes ? runtime.shapes->Shape(types[i].shape) : nullptr;
    }
}
