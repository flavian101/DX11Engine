#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderPass.h"
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace DXEngine
{
    class Font;

    // ==================================================================
    // ScreenPass: what a game has over its picture (ScreenDrawList): text, pictures, bars. After the anti-aliasing, so letters are drawn once and
    // sharp, at the picture's full size whatever the scene is drawn at. An empty list costs nothing.
    //
    // The letters of a font are one texture, sent again when it has new ones. Pictures are read by name when they are first in a list, and kept; one that
    // cannot be read is said once and drawn as a plain colour.
    //
    // Reads:  ctx.screen     (Screen.vs/ps.hlsl, laid over the picture, premultiplied)
    // ==================================================================
    class ScreenPass final : public RenderPass
    {
    public:
        bool Initialize(FrameContext& ctx) override;
        void Declare(const FrameContext& ctx, PassUse& use) const override;
        void Execute(FrameContext& ctx) override;
        void EndFrame() override;
        void Shutdown() override;
        void Programs(const FrameContext& ctx, std::vector<const char*>& programs) const override;

        // Files were changed, renamed or deleted: read again.
        void ForgetPictures() { m_Pictures.clear(); m_Letters.clear(); }

    private:
        struct Letters { std::weak_ptr<Font> font; std::shared_ptr<RHI::ITexture> texture; uint32_t version = 0; };
        RHI::ITexture* PictureOf(FrameContext& ctx, const std::string& name);
        RHI::ITexture* LettersOf(FrameContext& ctx, const std::shared_ptr<Font>& font);

        std::shared_ptr<RHI::IBuffer> m_Constants, m_Quads;
        uint32_t m_Capacity = 0;
        std::unordered_map<std::string, std::shared_ptr<RHI::ITexture>> m_Pictures;      // null = it could not be read
        std::unordered_map<const Font*, Letters> m_Letters;
    };
}
