#pragma once
#include "../Core/FrameContext.h"
#include "renderer/ConstantBufferTypes.h"
#include <memory>

namespace DXEngine
{
    namespace RHI { class IBuffer; }

    // ==================================================================
    // InstanceSystem: uploads the world matrices that SceneExtraction (BatchQueue::instances) and ShadowPlanner
    // (ShadowFrame::instances) planned, so the vertex shaders can read Instances[InstanceBase + SV_InstanceID].
    //
    // Two buffers, because the scene passes and the shadow pass draw different lists: the scene's matrices
    // (FrameContext::instanceBuffer) and the shadow views' (ShadowFrame::instanceBuffer). Each grows in powers of two
    // and never shrinks, like the light buffers; growing replaces the buffer, which is safe because the FrameContext
    // pointers are re-set every frame. Instances past kMaxInstances are not uploaded: MeshDrawer skips the draws that
    // would read them and the count shows up in RenderStatistics::instancesDropped.
    //
    // Runs after SceneExtraction and ShadowSystem, before the passes. Does nothing when there is nothing to draw.
    // ==================================================================
    class InstanceSystem
    {
    public:
        bool Initialize(RenderServices& services);
        void Upload(FrameContext& ctx);

    private:
        // One growing structured buffer of InstanceGPU.
        struct Growing
        {
            std::shared_ptr<RHI::IBuffer> buffer;
            uint32_t capacity = 0;        // elements the buffer can hold
        };

        // Writes `instances` to `target`, growing it first when needed. Returns how many elements are valid in the
        // buffer afterwards (0 when there is nothing to upload or no buffer).
        static uint32_t UploadTo(FrameContext& ctx, Growing& target, const char* name,
                                 const std::vector<InstanceGPU>& instances, uint32_t& dropped);

        Growing m_Scene;
        Growing m_Shadow;
    };
}
