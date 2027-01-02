#pragma once
#include <array>
#include <cstdint>
#include <memory>

namespace DXEngine
{
    namespace RHI { class ITexture; }

    // ==================================================================
    // The pictures that the passes of one view hand to each other. A pass says which of them it reads, changes and makes (RenderPass::Declare),
    // and RenderGraph goes by that. What only ONE pass uses is not here: it takes it from the TexturePool.
    // ==================================================================
    enum class FramePicture : uint8_t
    {
        ShadowAtlas,     // what the lights see: depth, every light's tiles in one (ShadowSystem's texture)
        SceneColor,      // the scene as linear HDR light, RGBA16F. As big as FrameContext::sceneSize until TemporalPass puts its smoothed picture in
                         // its place, which is as big as the output
        SceneDepth,      // ... and its depth, of the same size. Of the solid things: ForwardPass(transparent) sees to that
        Clouds,          // the procedural sky's clouds, for the dome to lay over the sky. None: it draws them itself
        AmbientLight,    // the part of SceneColor's light that came from all around, of the opaque things
        Motion,          // how far moving things went since the last picture. None: nothing moved
        Exposure,        // how far the eye is open, one texel (exposure.hlsli). None: the exposure set by hand alone
        Bloom,           // the finished glow, half size
        ToneMapped,      // the picture between the tone mapping and FxaaPass
        Output,          // the finished picture: the window's back buffer, or the view's texture
        Count
    };
    const char* NameOf(FramePicture picture);

    using PictureMask = uint32_t;                                                       // a bit for each
    constexpr PictureMask MaskOf(FramePicture picture) { return 1u << static_cast<uint32_t>(picture); }
    static_assert(static_cast<uint32_t>(FramePicture::Count) <= 32);

    // Where they are. While a pass runs it gets only what it said it uses; anything else is null, and said once: what a pass says about itself is
    // what it does, or the picture shows it. Nothing keeps one of these pointers past the view's picture.
    class FramePictures
    {
    public:
        // Null: there is none in this view, or it could not be made.
        RHI::ITexture* operator[](FramePicture picture) const;

        // Somebody else's texture (the view's, a system's), which stays his.
        void Put(FramePicture picture, RHI::ITexture* texture);
        // One that is let go of after the last pass that uses the picture (TexturePool::Take), or kept by others as well.
        void Put(FramePicture picture, std::shared_ptr<RHI::ITexture> texture);

        // ---- RenderGraph's
        void BeginPass(const char* name, PictureMask reads, PictureMask makes) { m_Pass = name; m_Reads = reads; m_Makes = makes; }
        void EndPass() { m_Pass = nullptr; }
        void Drop(PictureMask pictures);

    private:
        bool MayPut(FramePicture picture) const;
        void Report(FramePicture picture, const char* what) const;

        std::array<RHI::ITexture*, static_cast<size_t>(FramePicture::Count)> m_Textures{};
        std::array<std::shared_ptr<RHI::ITexture>, static_cast<size_t>(FramePicture::Count)> m_Held;      // null for somebody else's
        const char* m_Pass = nullptr;                                                                // the one that runs; null: none does, and everything can be seen
        PictureMask m_Reads = 0, m_Makes = 0;
    };
}
