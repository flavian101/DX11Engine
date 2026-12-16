#include "dxpch.h"
#include "core/Log.h"
#include "TonemapPass.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    bool TonemapPass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.ToneMap", sizeof(ToneMapConstants));
        return m_Constants != nullptr;
    }

    void TonemapPass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        if (!cmd || !m_Constants || !ctx.targets.color || !ctx.targets.output)
            return;

        // Both come from caches that survive hot reload: a shader that stops compiling keeps the old program, and the
        // pipeline is looked up by the program's identity, so an edit of Tonemap.ps.hlsl shows without a restart.
        std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetPostProcessShader("Tonemap.ps.hlsl");
        std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetFullscreenPipeline(program);
        if (!pipeline)
        {
            // Never leave the output unwritten: a view texture that nobody wrote is transparent, and the editor shows a blank
            // panel with no hint why. Magenta says "the tone-mapping shader is missing or does not compile".
            cmd->ClearRenderTarget(ctx.targets.output, 1.0f, 0.0f, 1.0f, 1.0f);
            static bool reported = false;
            if (!reported)
            {
                reported = true;
                Log::Error("Renderer", program ? "TonemapPass: the fullscreen pipeline could not be created (see the lines above)"
                                                     : "TonemapPass: Tonemap.ps.hlsl / Fullscreen.vs.hlsl did not compile or could not be read (see the shader errors)");
            }
            return;
        }

        const RenderEnvironment& env = ctx.environment;
        ToneMapConstants constants{};
        constants.exposureScale = ExposureScale(env.exposureEV);
        constants.toneMapper    = IsValid(env.toneMapper) ? static_cast<uint32_t>(env.toneMapper) : static_cast<uint32_t>(ToneMapper::Linear);
        constants.gamma         = env.gamma;
        m_Constants->Update(&constants, sizeof(constants), 0);

        // The output first: that unbinds the HDR target as a render target, so it can be read as a texture right after.
        cmd->SetRenderTarget(ctx.targets.output, nullptr);

        RHI::ViewportDesc vp;
        vp.width    = static_cast<float>(ctx.targets.output->GetWidth());
        vp.height   = static_cast<float>(ctx.targets.output->GetHeight());
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;
        cmd->SetViewport(vp);

        cmd->SetPipeline(pipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetTexture(ctx.targets.color, SRV_PostSource, RHI::ShaderStage::Pixel);
        cmd->Draw(3);

        // The next picture draws into the HDR target again: leave nothing bound to it as a texture.
        cmd->SetTexture(nullptr, SRV_PostSource, RHI::ShaderStage::Pixel);
    }
}
