#include "dxpch.h"
#include "SelectionOutlinePass.h"
#include "../Cache/ResourceCache.h"
#include "../Core/SeeThrough.h"
#include "../ShaderCache.h"
#include "camera/Camera.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/ConstantBufferTypes.h"

namespace DXEngine
{
    bool SelectionOutlinePass::Initialize(FrameContext& ctx)
    {
        m_Constants = ctx.services->resources->GetOrCreateConstantBuffer("Post.SelectionOutline", sizeof(OutlineConstants));
        return m_Constants != nullptr && m_Drawer.Initialize(ctx);
    }

    bool SelectionOutlinePass::EnsureMask(FrameContext& ctx, uint32_t width, uint32_t height)
    {
        if (m_Mask && m_Mask->GetWidth() == width && m_Mask->GetHeight() == height) return true;
        RHI::TextureDesc desc;
        desc.format = RHI::TextureFormat::RGBA8_UNORM;
        desc.width = width;
        desc.height = height;
        desc.isRenderTarget = true;
        desc.debugName = "SelectionOutline.Mask";
        m_Mask = ctx.services->device->CreateTexture(desc);
        return m_Mask != nullptr;
    }

    void SelectionOutlinePass::Execute(FrameContext& ctx)
    {
        RHI::ICommandBuffer* cmd = ctx.cmd;
        const std::vector<DrawItem>& items = ctx.batches.highlighted;
        if (items.empty() || !cmd || !m_Constants || !ctx.targets.output || !ctx.targets.depth || !ctx.targets.color) return;

        const uint32_t width = ctx.targets.color->GetWidth(), height = ctx.targets.color->GetHeight();
        if (width == 0 || height == 0 || !EnsureMask(ctx, width, height)) return;

        ShaderCache& shaders = *ctx.services->shaders;
        const std::shared_ptr<ShaderProgram> mask = shaders.GetPostProcessShader("SelectionMask.ps.hlsl");
        const std::shared_ptr<ShaderProgram> outline = shaders.GetPostProcessShader("SelectionOutline.ps.hlsl");
        const std::shared_ptr<RHI::IPipeline> outlinePipeline = ctx.services->resources->GetFullscreenPipeline(outline, RHI::BlendMode::AlphaBlend);
        if (!mask || !outlinePipeline) return;

        RHI::ViewportDesc vp;
        vp.width = static_cast<float>(width);
        vp.height = static_cast<float>(height);
        vp.minDepth = 0.0f;
        vp.maxDepth = 1.0f;

        // ---- 1. the mask: covered (no depth test), then in front (depth tested; the scene's depth is only read)
        cmd->SetTexture(nullptr, SRV_HighlightMask, RHI::ShaderStage::Pixel);
        cmd->SetRenderTarget(m_Mask.get(), ctx.targets.depth);
        cmd->ClearRenderTarget(m_Mask.get(), 0.0f, 0.0f, 0.0f, 0.0f);
        cmd->SetViewport(vp);
        m_Drawer.BeginPrepass(ctx, true);        // steady: the outline must not tremble with the temporal anti-aliasing's jitter
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        for (const bool depthTested : { false, true })
        {
            HighlightStyle current = HighlightStyle::None;
            for (const DrawItem& item : items)
            {
                if (item.highlight != current)         // the list is sorted by style: one upload per style and draw
                {
                    current = item.highlight;
                    HighlightMaskConstants constants{};
                    constants.visible = depthTested ? 1.0f : 0.0f;
                    constants.style = static_cast<float>(current) / 3.0f;
                    m_Constants->Update(&constants, sizeof(constants), 0);
                }
                m_Drawer.DrawHighlightMask(ctx, item, mask, depthTested);
            }
        }

        // ---- 2. the outline, over the finished picture
        const OutlineSettings& s = ctx.outline;
        OutlineConstants constants{};
        constants.colours[1] = { s.hover[0], s.hover[1], s.hover[2], 0.9f };
        constants.colours[2] = { s.selected[0], s.selected[1], s.selected[2], 1.0f };
        constants.colours[3] = { s.primary[0], s.primary[1], s.primary[2], 1.0f };
        constants.width = std::max(1.0f, s.width);
        constants.hiddenAlpha = s.hiddenAlpha;
        m_Constants->Update(&constants, sizeof(constants), 0);

        // Every pixel looks at all the ones around it: only where an outline can be, not the whole picture for one small thing.
        SeeThrough::Rect where{ 1.0f, 1.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT4X4 viewProjection;
        DirectX::XMStoreFloat4x4(&viewProjection, ctx.camera ? DirectX::XMMatrixMultiply(ctx.camera->GetViewMatrix(), ctx.camera->GetProjectionMatrix())
                                                             : DirectX::XMMatrixIdentity());
        for (const DrawItem& item : items)
        {
            const SeeThrough::Rect r = ctx.camera ? SeeThrough::OnScreen(item.bounds, viewProjection) : SeeThrough::Rect{};
            where = { std::min(where.x0, r.x0), std::min(where.y0, r.y0), std::max(where.x1, r.x1), std::max(where.y1, r.y1) };
        }
        const float outWidth = static_cast<float>(ctx.targets.output->GetWidth()), outHeight = static_cast<float>(ctx.targets.output->GetHeight());
        const float around = std::ceil(constants.width) + 2.0f;
        const float left = std::max(0.0f, std::floor(where.x0 * outWidth - around)), top = std::max(0.0f, std::floor(where.y0 * outHeight - around));
        const float right = std::min(outWidth, std::ceil(where.x1 * outWidth + around)), bottom = std::min(outHeight, std::ceil(where.y1 * outHeight + around));
        if (right <= left || bottom <= top) return;

        cmd->SetRenderTarget(ctx.targets.output, nullptr);
        RHI::ViewportDesc out = vp;                      // (the shader goes by the pixel's place in the picture, not in the viewport)
        out.x = left;
        out.y = top;
        out.width = right - left;
        out.height = bottom - top;
        cmd->SetViewport(out);
        cmd->SetPipeline(outlinePipeline.get());
        cmd->SetConstantBuffer(m_Constants.get(), CB_Post_Process, RHI::ShaderStage::Pixel);
        cmd->SetTexture(m_Mask.get(), SRV_HighlightMask, RHI::ShaderStage::Pixel);
        cmd->Draw(3);
        cmd->SetTexture(nullptr, SRV_HighlightMask, RHI::ShaderStage::Pixel);
    }
}
