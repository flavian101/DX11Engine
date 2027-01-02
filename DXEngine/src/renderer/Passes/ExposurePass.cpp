#include "dxpch.h"
#include "core/Log.h"
#include "ExposurePass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/AutoExposure.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"
#include <cstring>

namespace DXEngine
{
    bool ExposurePass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.Exposure", sizeof(ExposureConstants));
        return m_Constants != nullptr;
    }

    void ExposurePass::Programs(const FrameContext& ctx, std::vector<const char*>& programs) const
    {
        if (ctx.exposureState) programs.insert(programs.end(), { "ExposureMeter.ps.hlsl", "ExposureAdapt.ps.hlsl" });
    }

    void ExposurePass::Declare(const FrameContext& ctx, PassUse& use) const
    {
        if (!ctx.exposureState) return;
        use.Reads(FramePicture::SceneColor);
        use.Makes(FramePicture::Exposure);
    }

    void ExposurePass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        RHI::ITexture* scene = ctx.pictures[FramePicture::SceneColor];
        if (!cmd || !m_Constants || !scene) return;
        ExposureState& state = *ctx.exposureState;

        if (!state.cells || !state.adapted[0] || !state.adapted[1])
        {
            RHI::TextureDesc desc;
            desc.isRenderTarget = true;
            desc.format = RHI::TextureFormat::R16_FLOAT;
            desc.width = AutoExposure::kCellsX;
            desc.height = AutoExposure::kCellsY;
            desc.debugName = "Exposure.Cells";
            state.started = false;
            try
            {
                state.cells = ctx.services->device->CreateTexture(desc);
                desc.format = RHI::TextureFormat::RG32_FLOAT;
                desc.width = desc.height = 1;
                desc.debugName = "Exposure.Adapted";
                for (auto& texture : state.adapted) texture = ctx.services->device->CreateTexture(desc);
            }
            catch (const std::exception& e)                      // the picture then has the exposure set by hand
            {
                static bool reported = false;
                if (!reported) { reported = true; Log::Warning("Renderer", std::string("ExposurePass: ") + e.what()); }
                return;
            }
            state.readback = ctx.services->device->CreateTextureReadback();
        }

        ShaderCache& shaders = *ctx.services->shaders;
        const std::shared_ptr<RHI::IPipeline> meter = ctx.services->resources->GetFullscreenPipeline(shaders.GetPostProcessShader("ExposureMeter.ps.hlsl"));
        const std::shared_ptr<RHI::IPipeline> adapt = ctx.services->resources->GetFullscreenPipeline(shaders.GetPostProcessShader("ExposureAdapt.ps.hlsl"));
        RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler();
        if (!meter || !adapt || !clamp) return;                  // a shader that does not compile

        const ExposureConstants constants = AutoExposure::MakeConstants(ctx.environment.autoExposure, ctx.totalTime - state.time, state.started);
        state.time = ctx.totalTime;
        m_Constants->Update(&constants, sizeof(constants), 0);

        const auto draw = [&](RHI::IPipeline* pipeline, RHI::ITexture* from, RHI::ITexture* before, RHI::ITexture* into)
        {
            cmd->SetRenderTarget(into, nullptr);                 // first: that unbinds what was drawn, to be read
            RHI::ViewportDesc vp;
            vp.width = static_cast<float>(into->GetWidth());
            vp.height = static_cast<float>(into->GetHeight());
            vp.minDepth = 0.0f;
            vp.maxDepth = 1.0f;
            cmd->SetViewport(vp);
            cmd->SetPipeline(pipeline);
            cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
            cmd->SetSampler(clamp, 2, RHI::ShaderStage::Pixel);
            cmd->SetTexture(from, SRV_PostSource, RHI::ShaderStage::Pixel);
            cmd->SetTexture(before, SRV_Exposure, RHI::ShaderStage::Pixel);
            cmd->Draw(3);
            cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
            cmd->SetTexture(nullptr, SRV_Exposure, RHI::ShaderStage::Pixel);
        };
        const int next = 1 - state.newest;
        draw(meter.get(), scene, nullptr, state.cells.get());
        draw(adapt.get(), state.cells.get(), state.started ? state.adapted[state.newest].get() : nullptr, state.adapted[next].get());
        state.newest = next;
        state.started = true;
        ctx.pictures.Put(FramePicture::Exposure, state.adapted[next]);

        if (state.readback)
        {
            std::vector<uint8_t> bytes;
            if (state.readback->Latest(bytes) && bytes.size() >= 2 * sizeof(float))
            {
                float values[2];
                std::memcpy(values, bytes.data(), sizeof(values));
                state.reading = { values[0], values[1] };
                state.hasReading = true;
            }
            state.readback->Request(state.adapted[next].get());
        }
        cmd->SetRenderTargets(nullptr, 0, nullptr);              // (the texel is read from here on: it is nobody's target any more)
    }
}
