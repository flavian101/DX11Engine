#include "dxpch.h"
#include "InstanceSystem.h"
#include "../Cache/ResourceCache.h"
#include "RHI/GraphicsDevice.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        constexpr const char* kSceneInstancesName  = "Scene.Instances";
        constexpr const char* kShadowInstancesName = "Shadow.Instances";
    }

    bool InstanceSystem::Initialize(RenderServices& services)
    {
        m_Scene.capacity  = kMinInstanceCapacity;
        m_Shadow.capacity = kMinInstanceCapacity;
        m_Scene.buffer  = services.resources->GetOrCreateStructuredBuffer(kSceneInstancesName,  sizeof(InstanceGPU), m_Scene.capacity);
        m_Shadow.buffer = services.resources->GetOrCreateStructuredBuffer(kShadowInstancesName, sizeof(InstanceGPU), m_Shadow.capacity);
        return m_Scene.buffer && m_Shadow.buffer;
    }

    uint32_t InstanceSystem::UploadTo(FrameContext& ctx, Growing& target, const char* name,
                                      const std::vector<InstanceGPU>& instances, uint32_t& dropped)
    {
        if (!target.buffer || instances.empty()) return 0;

        const uint32_t wanted = InstanceBufferCapacityFor(static_cast<uint32_t>(instances.size()));
        if (wanted > target.capacity)
        {
            auto bigger = ctx.services->resources->GetOrCreateStructuredBuffer(name, sizeof(InstanceGPU), wanted);
            if (bigger)
            {
                target.buffer   = std::move(bigger);
                target.capacity = wanted;
            }
            // else: keep the old buffer and upload what fits (counted as dropped below)
        }

        const uint32_t usable = (std::min)(static_cast<uint32_t>(instances.size()), (std::min)(target.capacity, kMaxInstances));
        dropped += static_cast<uint32_t>(instances.size()) - usable;

        // A dynamic buffer's Update replaces ALL of its contents: write the whole live range in one go.
        target.buffer->Update(instances.data(), usable * static_cast<uint32_t>(sizeof(InstanceGPU)), 0);
        return usable;
    }

    void InstanceSystem::Upload(FrameContext& ctx)
    {
        uint32_t dropped = 0;

        const uint32_t sceneValid = UploadTo(ctx, m_Scene, kSceneInstancesName, ctx.batches.instances, dropped);
        ctx.instanceBuffer = sceneValid ? m_Scene.buffer.get() : nullptr;
        ctx.instanceCount  = sceneValid;

        const uint32_t shadowValid = UploadTo(ctx, m_Shadow, kShadowInstancesName, ctx.shadows.instances, dropped);
        ctx.shadows.instanceBuffer = shadowValid ? m_Shadow.buffer.get() : nullptr;
        ctx.shadows.instanceCount  = shadowValid;

        ctx.stats.instancesDropped += dropped;
    }
}
