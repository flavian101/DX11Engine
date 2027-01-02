#include "dxpch.h"
#include "core/Log.h"
#include "RenderView.h"
#include "TemporalState.h"
#include "AutoExposure.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"

namespace DXEngine
{
    RenderView::RenderView(Renderer* owner, std::string name)
        : m_Owner(owner), m_Name(std::move(name))
    {
    }

    RenderView::~RenderView()
    {
        if (m_Owner)
            m_Owner->UnregisterView(this);
        ReleaseTargets();
    }

    void RenderView::ReleaseTargets()
    {
        m_Color.reset();
        m_Depth.reset();
        m_Hdr.reset();
        m_Temporal.reset();
        m_Exposure.reset();
        m_Size = {};
        m_PictureSize = {};
        m_HdrSize = {};
    }

    void RenderView::ApplyAntiAliasing(AntiAliasing method)
    {
        if (method != AntiAliasing::Temporal) m_Temporal.reset();
        else if (!m_Temporal) m_Temporal = std::make_unique<TemporalState>();
    }

    void RenderView::RestartExposure()
    {
        if (m_Exposure) m_Exposure->started = false;
    }

    void RenderView::ApplyAutoExposure(bool wanted)
    {
        if (!wanted) m_Exposure.reset();
        else if (!m_Exposure) m_Exposure = std::make_unique<ExposureState>();
    }

    std::optional<ExposureReading> RenderView::GetAutoExposure() const
    {
        if (!m_Exposure || !m_Exposure->hasReading) return std::nullopt;
        return m_Exposure->reading;
    }

    void RenderView::ApplySize(RHI::IGraphicsDevice& device, float renderScale)
    {
        const uint32_t maxSize = device.GetCapabilities().maxTextureSize;
        const SceneTargetSize want = ResolveSceneTargetSize(m_RequestWidth, m_RequestHeight, maxSize);

        // ---- the output texture (only for a view with a size)
        if (want != m_Size || (m_Color != nullptr) != want.Enabled())
        {
            m_Color.reset();
            m_Size = {};

            if (want.Enabled())
            {
                RHI::TextureDesc color;
                color.width  = want.width;
                color.height = want.height;
                color.format = RHI::TextureFormat::RGBA8_UNORM;        // the same as the back buffer: the tone-mapping pass writes display-encoded values
                color.isRenderTarget = true;
                color.debugName = m_Name + ".Color";

                try
                {
                    m_Color = device.CreateTexture(color);
                    m_Size  = want;
                }
                catch (const std::exception& e)       // D3D11Texture reports failure by throwing
                {
                    Log::Warning("Renderer", "the texture of view '" + m_Name + "' could not be created, drawing into the back buffer: " + e.what());
                    m_Color.reset();
                    m_Size = {};
                    m_RequestWidth = m_RequestHeight = 0;   // do not retry (and log) every frame
                }
            }
        }

        // ---- the HDR scene target: as big as the picture it becomes. A view with a texture: that texture's size. A view
        // that draws into the window: the back buffer's size (it follows every resize because it is asked about every frame).
        m_PictureSize = m_Size.Enabled()
            ? m_Size
            : ResolveSceneTargetSize(static_cast<int>(device.GetBackBufferWidth()), static_cast<int>(device.GetBackBufferHeight()), maxSize);

        // Its depth has its size. In the window, and not drawn smaller (renderScale), that is the device's depth buffer.
        const SceneTargetSize hdrWant{ ScaledSide(m_PictureSize.width, renderScale), ScaledSide(m_PictureSize.height, renderScale) };
        const bool ownDepth = m_Size.Enabled() || hdrWant != m_PictureSize;

        if (hdrWant == m_HdrSize && (m_Hdr != nullptr) == hdrWant.Enabled() && (m_Depth != nullptr) == (ownDepth && hdrWant.Enabled()))
            return;

        m_Hdr.reset();
        m_Depth.reset();
        m_HdrSize = {};
        if (!hdrWant.Enabled())
            return;                                   // no window size yet (minimised): Renderer::Render skips the frame

        RHI::TextureDesc hdr;
        hdr.width  = hdrWant.width;
        hdr.height = hdrWant.height;
        hdr.format = RHI::TextureFormat::RGBA16_FLOAT;
        hdr.isRenderTarget = true;
        hdr.debugName = m_Name + ".Hdr";
        try
        {
            m_Hdr = device.CreateTexture(hdr);
            if (ownDepth)
            {
                RHI::TextureDesc depth;
                depth.width  = hdrWant.width;
                depth.height = hdrWant.height;
                depth.format = RHI::TextureFormat::D24_UNORM_S8_UINT;  // the same as the device's depth buffer
                depth.isDepthStencil = true;
                depth.debugName = m_Name + ".Depth";
                m_Depth = device.CreateTexture(depth);
            }
            m_HdrSize = hdrWant;
        }
        catch (const std::exception& e)
        {
            Log::Error("Renderer", "the HDR scene target of view '" + m_Name + "' could not be created: " + e.what());
            m_Hdr.reset();
            m_Depth.reset();
        }
    }
}
