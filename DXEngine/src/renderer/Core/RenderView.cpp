#include "dxpch.h"
#include "RenderView.h"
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
        m_Size = {};
        m_HdrSize = {};
    }

    void RenderView::ApplySize(RHI::IGraphicsDevice& device)
    {
        const uint32_t maxSize = device.GetCapabilities().maxTextureSize;
        const SceneTargetSize want = ResolveSceneTargetSize(m_RequestWidth, m_RequestHeight, maxSize);

        // ---- the output texture + its depth (only for a view with a size)
        if (want != m_Size || (m_Color != nullptr) != want.Enabled())
        {
            m_Color.reset();
            m_Depth.reset();
            m_Size = {};

            if (want.Enabled())
            {
                RHI::TextureDesc color;
                color.width  = want.width;
                color.height = want.height;
                color.format = RHI::TextureFormat::RGBA8_UNORM;        // the same as the back buffer: the tone-mapping pass writes display-encoded values
                color.isRenderTarget = true;
                color.debugName = m_Name + ".Color";

                RHI::TextureDesc depth = color;
                depth.format = RHI::TextureFormat::D24_UNORM_S8_UINT;  // the same as the device's depth buffer
                depth.isRenderTarget = false;
                depth.isDepthStencil = true;
                depth.debugName = m_Name + ".Depth";

                try
                {
                    m_Color = device.CreateTexture(color);
                    m_Depth = device.CreateTexture(depth);
                    m_Size  = want;
                }
                catch (const std::exception& e)       // D3D11Texture reports failure by throwing
                {
                    OutputDebugStringA(("WARNING: the texture of view '" + m_Name + "' could not be created, drawing into the back buffer: " + e.what() + "\n").c_str());
                    m_Color.reset();
                    m_Depth.reset();
                    m_Size = {};
                    m_RequestWidth = m_RequestHeight = 0;   // do not retry (and log) every frame
                }
            }
        }

        // ---- the HDR scene target: as big as the picture it becomes. A view with a texture: that texture's size. A view
        // that draws into the window: the back buffer's size (it has to match the device's depth buffer, which is the
        // back buffer's size, and it follows every resize because it is asked about every frame).
        const SceneTargetSize hdrWant = m_Size.Enabled()
            ? m_Size
            : ResolveSceneTargetSize(static_cast<int>(device.GetBackBufferWidth()), static_cast<int>(device.GetBackBufferHeight()), maxSize);

        if (hdrWant == m_HdrSize && (m_Hdr != nullptr) == hdrWant.Enabled())
            return;

        m_Hdr.reset();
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
            m_HdrSize = hdrWant;
        }
        catch (const std::exception& e)
        {
            OutputDebugStringA(("ERROR: the HDR scene target of view '" + m_Name + "' could not be created: " + e.what() + "\n").c_str());
            m_Hdr.reset();
        }
    }
}
