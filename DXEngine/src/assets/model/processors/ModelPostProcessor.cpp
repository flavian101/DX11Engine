#include "dxpch.h"
#include "core/Log.h"
#include "ModelPostProcessor.h"
#include "core/LoadProgress.h"
#include "assets/model/ModelAsset.h"
#include "scene/animation/AnimationEvaluator.h"
#include "resources/mesh/SkinnedBounds.h"
#include "resources/mesh/Mesh.h"
#include "resources/mesh/MeshResource.h"
#include "resources/material/Material.h"
#include "core/JobSystem.h"
#include <algorithm>
#include <atomic>
#include <chrono>

namespace DXEngine {

    void ModelPostProcessor::PostProcess(const std::shared_ptr<ModelAsset>& asset, const ModelLoadOptions& options)
    {
        if (!asset)
            return;

        EnsureDefaultMaterials(asset);

        if (options.globalScale != 1.0f)
            asset->ApplyScale(options.globalScale);          // the root node carries it
        if (options.zUp)
            asset->TurnZUpToYUp();

        if (options.optimizeMeshes)
            OptimizeModel(asset);
        if (options.lodLevels > 0)
            GenerateLods(asset, options);                  // after the optimisation: the levels are made of the optimised triangles

        UpdateSkinnedBounds(asset);                        // after the optimisation: it reorders the vertices

        ValidateModel(asset);
    }

    void ModelPostProcessor::EnsureDefaultMaterials(const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset)
            return;

        std::shared_ptr<Material> unseen;            // one for all collision shapes: for somebody who wants to see one
        for (size_t i = 0; i < asset->meshes.size(); i++) {
            auto& mesh = asset->meshes[i].mesh;
            if (!mesh || !mesh->IsValid())
                continue;
            if (!asset->meshes[i].seen) {
                if (!unseen) asset->materials.push_back(unseen = MaterialFactory::CreateLitMaterial("Collision"));
                for (size_t j = 0; j < std::max(size_t(1), mesh->GetSubmeshCount()); j++) mesh->SetMaterial(j, unseen);
                continue;
            }

            // a submesh without a material gets a plain lit one (and is listed with the asset's materials)
            const size_t submeshCount = std::max(size_t(1), mesh->GetSubmeshCount());
            for (size_t j = 0; j < submeshCount; j++) {
                if (!mesh->HasMaterial(j)) {
                    auto defaultMaterial = MaterialFactory::CreateLitMaterial(
                        "DefaultMaterial_" + std::to_string(i) + "_" + std::to_string(j));
                    mesh->SetMaterial(j, defaultMaterial);
                    asset->materials.push_back(std::move(defaultMaterial));
                }
            }
        }
    }

    void ModelPostProcessor::OptimizeModel(const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset)
            return;

        size_t reordered = 0;
        for (ModelMesh& entry : asset->meshes) {
            if (entry.mesh && entry.mesh->GetResource() && entry.mesh->GetResource()->GetLodCount() > 1) continue;      // (the file's own levels: done, see ModelLoader)
            if (entry.mesh && entry.mesh->IsValid() && entry.mesh->OptimizeForRendering())
                ++reordered;
        }

        Log::Trace("Import", "ModelPostProcessor: vertex cache and fetch order improved for " +
            std::to_string(reordered) + " of " + std::to_string(asset->meshes.size()) + " meshes");
    }

    void ModelPostProcessor::GenerateLods(const std::shared_ptr<ModelAsset>& asset, const ModelLoadOptions& options)
    {
        const auto started = std::chrono::steady_clock::now();
        LodSettings settings;
        settings.levels = options.lodLevels;
        settings.reduction = options.lodReduction;

        // every mesh on its own (each once, should two entries share one): the simplifier reads only its mesh, and no mesh is drawn while
        // the model loads
        std::vector<Mesh*> meshes;
        uint32_t fromFile = 0;                                          // these have levels an artist made
        for (const ModelMesh& entry : asset->meshes)
            if (entry.mesh && entry.mesh->IsValid() && entry.mesh->GetResource()->GetLodCount() > 1) ++fromFile;
            else if (entry.seen && entry.mesh && entry.mesh->IsValid() && std::find(meshes.begin(), meshes.end(), entry.mesh.get()) == meshes.end())
                meshes.push_back(entry.mesh.get());
        std::atomic<uint32_t> made{ 0 };
        const std::atomic<bool>* stop = LoadProgress::StopFlag();      // (of this thread: the workers have none)
        JobSystem::Get().ParallelFor(meshes.size(), [&](size_t i)
        {
            if (stop && stop->load(std::memory_order_relaxed)) return;
            if (meshes[i]->GenerateLods(settings) > 0) made.fetch_add(1);
        });
        asset->loadTimes.lodMeshes = made.load() + fromFile;
        asset->loadTimes.lods = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    }

    void ModelPostProcessor::UpdateSkinnedBounds(const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset || !asset->IsSkinned())
            return;

        // the poses a mesh can take: the bind pose (a clip without channels) and 16 samples across every clip
        std::vector<std::vector<DirectX::XMFLOAT4X4>> poses;
        AnimationEvaluator evaluator;
        {
            AnimationClip bind("bind", 1.0f);
            poses.emplace_back();
            evaluator.Evaluate(bind, *asset->skeleton, 0.0f, poses.back());
        }
        constexpr int kSamplesPerClip = 16;
        for (const auto& clip : asset->clips)
        {
            if (!clip || clip->GetDurationSeconds() <= 0.0f) continue;
            for (int s = 0; s <= kSamplesPerClip; ++s)
            {
                poses.emplace_back();
                evaluator.Evaluate(*clip, *asset->skeleton, clip->GetDurationSeconds() * static_cast<float>(s) / kSamplesPerClip, poses.back());
            }
        }

        for (const ModelMesh& entry : asset->meshes)
        {
            if (!entry.skinned || !entry.mesh || !entry.mesh->GetResource() || !entry.mesh->GetResource()->GetVertexData())
                continue;
            auto& resource = *entry.mesh->GetResource();
            const VertexData& vertices = *resource.GetVertexData();

            std::vector<DirectX::XMFLOAT3> positions;
            std::vector<DirectX::XMINT4>   indices;
            std::vector<DirectX::XMFLOAT4> weights;
            const size_t count = vertices.GetVertexCount();
            positions.reserve(count); indices.reserve(count); weights.reserve(count);
            for (size_t v = 0; v < count; ++v)
            {
                positions.push_back(vertices.GetAttribute<DirectX::XMFLOAT3>(v, RHI::VertexAttributeType::Position));
                indices.push_back(vertices.GetAttribute<DirectX::XMINT4>(v, RHI::VertexAttributeType::BlendIndices));
                weights.push_back(vertices.GetAttribute<DirectX::XMFLOAT4>(v, RHI::VertexAttributeType::BlendWeights));
            }

            const SkinnedBounds::Box box = SkinnedBounds::Compute(positions, indices, weights, poses);
            if (!box.valid())
            {
                asset->warnings.push_back("Mesh '" + entry.name + "': the bounding box of the skinned mesh could not be computed; the raw vertex box is used");
                continue;
            }

            const DirectX::XMFLOAT3 center = { (box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f, (box.min.z + box.max.z) * 0.5f };
            const float radius = 0.5f * std::sqrt((box.max.x - box.min.x) * (box.max.x - box.min.x) +
                                                  (box.max.y - box.min.y) * (box.max.y - box.min.y) +
                                                  (box.max.z - box.min.z) * (box.max.z - box.min.z));
            resource.SetBounds(BoundingBox(box.min, box.max), BoundingSphere(center, radius));
        }
    }

    void ModelPostProcessor::ValidateModel(const std::shared_ptr<ModelAsset>& asset)
    {
        if (!asset)
            return;

        for (const std::string& problem : asset->Validate())
            asset->warnings.push_back("Validation: " + problem);

        for (size_t i = 0; i < asset->meshes.size(); i++) {
            const auto& mesh = asset->meshes[i].mesh;
            if (!mesh || !mesh->GetResource())
                continue;                                  // Validate() already reported it
            std::string errorMessage;
            if (!MeshUtils::ValidateMesh(*mesh->GetResource(), errorMessage))
                asset->warnings.push_back("Mesh '" + asset->meshes[i].name + "' failed validation: " + errorMessage);
        }

        if (asset->IsSkinned() && asset->clips.empty())
            asset->warnings.push_back("The model is skinned but the file has no animation: it stays in its bind pose");
        if (!asset->IsSkinned() && !asset->clips.empty())
            asset->warnings.push_back("The file has animation but no skinned mesh: the clips were ignored");

        for (size_t i = 0; i < asset->clips.size(); i++) {
            if (asset->clips[i] && asset->clips[i]->GetDuration() <= 0.0f)
                asset->warnings.push_back("Animation '" + asset->clips[i]->GetName() + "' has zero duration");
        }
    }
}
