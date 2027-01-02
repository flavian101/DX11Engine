#include "dxpch.h"
#include "core/Log.h"
#include "TemporalPass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/AntiAliasing.h"
#include "../Core/TemporalState.h"
#include "../ShaderCache.h"
#include "camera/Camera.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <algorithm>

namespace DXEngine
{
    using namespace DirectX;

    std::array<float, 9> TemporalPass::MiddleWeights(float jitterX, float jitterY)
    {
        std::array<float, 9> weights{};
        float sum = 0.0f;
        for (int i = 0; i < 9; ++i)
        {
            const float x = static_cast<float>(i % 3 - 1) - jitterX, y = static_cast<float>(i / 3 - 1) - jitterY;
            sum += weights[i] = std::exp(-6.0f * (x * x + y * y));
        }
        for (float& w : weights) w /= sum;
        return weights;
    }

    float TemporalPass::WeightOfNew(uint32_t count)
    {
        return std::max(1.0f / static_cast<float>(count + 1), 0.06f);
    }

    float TemporalPass::Enough(float renderScale)
    {
        // A point counts exp(-4.5 d^2) at d pixels from the middle: pi / 4.5 on average for one point a pixel. Some thirty scenes' worth.
        return 32.0f * 0.7f * renderScale * renderScale;
    }

    bool TemporalPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Temporal", sizeof(TemporalConstants));
        return m_Constants != nullptr;
    }

    void TemporalPass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        // (both: which one it is goes by how large the scene is drawn, and that changes while it runs)
        if (ctx.temporal) programs.insert(programs.end(), { "Temporal.ps.hlsl", "TemporalUpscale.ps.hlsl" });
    }

    void TemporalPass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (!ctx.temporal) return;
        use.Changes(FramePicture::SceneColor);
        use.Reads(FramePicture::SceneDepth);
        use.MayRead(FramePicture::Motion);
        use.MayRead(FramePicture::Exposure);
    }

    void TemporalPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* scene = ctx.pictures[FramePicture::SceneColor];
        RHI::ITexture* depth = ctx.pictures[FramePicture::SceneDepth];
        RHI::ITexture* motion = ctx.pictures[FramePicture::Motion];
        if (!cmd || !m_Constants || !ctx.camera || !scene || !depth) return;
        TemporalState& state = *ctx.temporal;
        const uint32_t width = ctx.outputSize.width, height = ctx.outputSize.height;
        const uint32_t sceneWidth = scene->GetWidth(), sceneHeight = scene->GetHeight();
        const bool upscale = sceneWidth != width || sceneHeight != height;

        const std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetPostProcessShader(upscale ? "TemporalUpscale.ps.hlsl" : "Temporal.ps.hlsl");
        const std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetFullscreenPipeline(program);
        for (auto& picture : state.pictures)
        {
            if (picture && picture->GetWidth() == width && picture->GetHeight() == height) continue;
            RHI::TextureDesc desc;
            desc.width = width;
            desc.height = height;
            desc.format = RHI::TextureFormat::RGBA16_FLOAT;
            desc.isRenderTarget = true;
            desc.debugName = "Temporal.Picture";
            picture.reset();
            try { picture = ctx.services->device->CreateTexture(desc); }
            catch (const std::exception& e) { Log::Warning("Renderer", std::string("TemporalPass: ") + e.what()); }
            state.count = 0;
        }
        if (!pipeline || !state.pictures[0] || !state.pictures[1])
        {
            state.Restart();                                 // the picture as it was drawn, and never a jittered one (count stays 0)
            state.failed = true;                             // nor a small one, from the next on
            return;
        }
        state.failed = false;

        XMFLOAT4X4 view, projection;
        XMStoreFloat4x4(&view, ctx.camera->GetViewMatrix());
        XMStoreFloat4x4(&projection, ctx.camera->GetProjectionMatrix());
        TemporalConstants constants{};
        constants.reprojection = Temporal::Reprojection(view, projection, state.view, state.projection);
        constants.jitter = ctx.jitter;
        constants.pictureSize = { static_cast<float>(width), static_cast<float>(height) };
        constants.sceneSize = { static_cast<float>(sceneWidth), static_cast<float>(sceneHeight) };
        constants.enough = Enough(constants.sceneSize.x / constants.pictureSize.x);
        constants.newWeight = WeightOfNew(state.count);
        constants.exposureScale = std::clamp(ExposureScale(ctx.environment.exposureEV), 1e-4f, 1e4f);
        constants.objectsMoved = motion ? 1.0f : 0.0f;
        const std::array<float, 9> middle = MiddleWeights(ctx.jitter.x * 0.5f * constants.pictureSize.x, ctx.jitter.y * -0.5f * constants.pictureSize.y);
        std::copy(middle.begin(), middle.end(), constants.middleWeights);
        m_Constants->Update(&constants, sizeof(constants), 0);

        RHI::ITexture* before = state.pictures[state.newest].get();
        const std::shared_ptr<RHI::ITexture> smoothed = state.pictures[1 - state.newest];
        cmd->SetRenderTarget(smoothed.get(), nullptr);             // first: that unbinds the scene and its depth, to be read
        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(width);
        vp.height = static_cast<float>(height);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);
        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetTexture(scene, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->SetTexture(depth, SRV_SceneDepth, RHI::ShaderStage::Pixel);
        cmd->SetTexture(state.count ? before : nullptr, SRV_TemporalHistory, RHI::ShaderStage::Pixel);
        cmd->SetTexture(motion, SRV_Motion, RHI::ShaderStage::Pixel);
        cmd->SetTexture(ctx.pictures[FramePicture::Exposure], SRV_Exposure, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        for (const uint32_t slot : { SRV_PostSource, SRV_SceneDepth, SRV_TemporalHistory, SRV_Motion, SRV_Exposure })
            cmd->SetTexture(nullptr, slot, RHI::ShaderStage::Pixel);

        ctx.pictures.Put(FramePicture::SceneColor, smoothed);
        ctx.smoothed = state.count > 0;
        state.newest = 1 - state.newest;
        state.count = std::min(state.count + 1, 1000u);
        ++state.index;
        state.view = view;
        state.projection = projection;
    }
}
