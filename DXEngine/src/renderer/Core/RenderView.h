#pragma once
#include "RenderTypes.h"
#include "SceneTarget.h"
#include <memory>
#include <optional>
#include <string>

namespace DXEngine
{
    class Renderer;
    class Scene;
    class Camera;
    struct TemporalState;
    struct ExposureState;
    struct ExposureReading;
    struct ScreenDrawList;
    namespace RHI { class IGraphicsDevice; class ITexture; }

    // ==================================================================
    // RenderView: one way of looking at a scene. It is WHERE a picture is drawn and how, not WHAT is drawn:
    //
    //   output       the window's back buffer (size 0 x 0, the default), or a colour + depth texture pair of the size
    //                asked for with SetSize (what an editor shows inside a panel). It holds the FINISHED picture: 8 bits per
    //                channel, tone mapped and encoded for the display.
    //   scene target a floating point (RGBA16F) texture of the same size, owned by the view: the scene is drawn into it as
    //                linear HDR light and TonemapPass turns it into the output. Every view has one, whatever its output is.
    //                (Smaller with AntiAliasingSettings::renderScale: TemporalPass then makes the full size of it.)
    //   clear colour what the scene target is cleared to before the scene is drawn (linear light, like everything in it)
    //   statistics   of the last time something was drawn through it
    //
    // The scene and the camera are arguments of Renderer::Render(view, scene, camera): the same scene can be drawn through
    // any number of views, each with its own camera (an editor viewport and a second one, a material preview).
    //
    // Everything GPU-side that is not a target is SHARED and lives in the Renderer: the device, the caches, the shadow
    // atlas, the light buffers. Views are drawn one after the other (each is recorded and submitted completely before the
    // next one starts), so sharing is safe.
    //
    // Lifetime: the Renderer owns the main view and hands out the others as unique_ptr (CreateView). A view may be
    // destroyed before or after the Renderer: if the Renderer goes first it releases every view's textures, so a view
    // that is destroyed later holds no GPU object.
    // ==================================================================
    class RenderView
    {
    public:
        ~RenderView();
        RenderView(const RenderView&) = delete;
        RenderView& operator=(const RenderView&) = delete;

        const std::string& GetName() const { return m_Name; }

        // Size of the texture to draw into; 0 or less on either side = draw into the window's back buffer. Applied at the
        // start of the next Render, never in the middle of a frame (the UI being built may still point at the old texture).
        // Sizes are clamped to what the device supports (ResolveSceneTargetSize).
        void SetSize(int width, int height) { m_RequestWidth = width; m_RequestHeight = height; }
        int  RequestedWidth() const  { return m_RequestWidth; }
        int  RequestedHeight() const { return m_RequestHeight; }

        // The texture this view's FINISHED picture lands in (8 bit, display encoded: what an editor shows in a panel), or null
        // while it draws into the back buffer. It is replaced when the size changes, so do not keep the pointer past the frame.
        RHI::ITexture* GetTexture() const { return m_Color.get(); }
        // The HDR scene target as it was drawn, before any anti-aliasing (null before the first Render, and while the window has no size). Same rule: not past the frame.
        RHI::ITexture* GetHdrTexture() const { return m_Hdr.get(); }
        bool DrawsToTexture() const { return m_Color != nullptr; }
        // The size that really exists (0 x 0 while there is no texture)
        SceneTargetSize GetTargetSize() const { return m_Size; }

        void SetClearColor(float r, float g, float b, float a = 1.0f)
        {
            m_Clear[0] = r; m_Clear[1] = g; m_Clear[2] = b; m_Clear[3] = a;
        }
        const float* GetClearColor() const { return m_Clear; }

        // How THIS view's edges are smoothed; nothing (the default) = as the renderer's settings say (RenderEnvironment::antiAliasing). A view
        // that draws single pictures (a thumbnail) wants Fxaa: Temporal needs several to work with.
        void SetAntiAliasing(std::optional<AntiAliasing> method) { m_AntiAliasing = method; }
        std::optional<AntiAliasing> GetAntiAliasing() const { return m_AntiAliasing; }

        // This view's exposure, in stops, whatever the scene's is; nothing (the default) = the scene's, automatic or not. For pictures that must
        // look the same whichever scene is open (a thumbnail).
        void SetFixedExposure(std::optional<float> stops) { m_FixedExposure = stops; }
        std::optional<float> GetFixedExposure() const { return m_FixedExposure; }
        // What the automatic exposure is at in this view, a few pictures ago; nothing while it is off or not known yet.
        std::optional<ExposureReading> GetAutoExposure() const;

        // The next picture has nothing to do with the last one (another scene was put into the same Scene): nothing is carried over, as after
        // Camera::Cut. Another Scene or Camera object, and a far jump, are noticed without it.
        void Cut() { m_Cut = true; }
        // Only the automatic exposure starts over: the same place, suddenly in quite another light.
        void RestartExposure();

        // Entities to outline in this view (an editor's selection and hover; empty = no outline, and the outline pass costs nothing).
        // A Highlight names ONE entity: an editor that wants a parent's subtree outlined lists the subtree. Kept until set again.
        void SetHighlights(std::vector<Highlight> highlights) { m_Highlights = std::move(highlights); }
        const std::vector<Highlight>& GetHighlights() const { return m_Highlights; }
        // The same for single scattered things (a handful: each is looked up every frame).
        void SetHighlightedThings(std::vector<HighlightedThing> things) { m_HighlightedThings = std::move(things); }
        const std::vector<HighlightedThing>& GetHighlightedThings() const { return m_HighlightedThings; }
        void SetOutline(const OutlineSettings& outline) { m_Outline = outline; }
        const OutlineSettings& GetOutline() const { return m_Outline; }
        // Lines over this view's picture (DrawnLines). Kept until set again; empty = none, and it costs nothing.
        void SetLines(std::vector<DrawnLines> lines) { m_Lines = std::move(lines); }
        const std::vector<DrawnLines>& GetLines() const { return m_Lines; }
        // What a game has over its picture (text, pictures, bars: ScreenDrawing::Build). Kept until set again; null or empty = nothing, and it costs nothing.
        void SetScreen(std::shared_ptr<const ScreenDrawList> screen) { m_Screen = std::move(screen); }
        const std::shared_ptr<const ScreenDrawList>& GetScreen() const { return m_Screen; }
        // Over all of that. Kept until set again.
        void SetCover(ScreenCover cover) { m_Cover = std::move(cover); }
        const ScreenCover& GetCover() const { return m_Cover; }
        // Entities this view does not draw at all (see HiddenSet), by entity. A hidden parent does not hide its children: list them.
        // Kept until set again; empty = nothing hidden, and it costs nothing.
        void SetHidden(std::vector<uint32_t> hidden) { m_Hidden = std::move(hidden); }
        const std::vector<uint32_t>& GetHidden() const { return m_Hidden; }
        // Its picture is light to go on with (a Reflection probe's), not something to look at: read GetHdrTexture. Nothing that belongs to an
        // eye or a screen is in it (glow, ambient occlusion, exposure, anti-aliasing), and the sky is as bright as it lights the scene.
        void SetForLight(bool on) { m_ForLight = on; }
        bool IsForLight() const { return m_ForLight; }

        // Of the last Render through this view (empty before the first one).
        const RenderStatistics& GetStats() const { return m_Stats; }

    private:
        friend class Renderer;
        RenderView(Renderer* owner, std::string name);

        // Makes the texture pair match the request. Renderer::Render calls it at the start of every draw.
        void ApplySize(RHI::IGraphicsDevice& device, float renderScale);
        // Makes what 'method' needs besides, and lets go of what it does not (after ApplySize)
        void ApplyAntiAliasing(RHI::IGraphicsDevice& device, AntiAliasing method);
        // The same for the ambient occlusion
        void ApplyAmbientOcclusion(RHI::IGraphicsDevice& device, bool wanted);
        void ApplyAutoExposure(bool wanted);
        void ReleaseTargets();

        Renderer*   m_Owner = nullptr;          // null once the Renderer is gone
        std::string m_Name;

        int m_RequestWidth  = 0;
        int m_RequestHeight = 0;
        SceneTargetSize m_Size;                 // what exists

        SceneTargetSize m_PictureSize;          // the output's size, or the back buffer's
        SceneTargetSize m_HdrSize;              // what exists of the HDR target: the picture's size, or less (renderScale)

        std::shared_ptr<RHI::ITexture> m_Color;   // the output texture (only when the view has a size)
        std::shared_ptr<RHI::ITexture> m_Depth;   // its depth (same)
        std::shared_ptr<RHI::ITexture> m_Hdr;     // the HDR scene target (always)
        std::shared_ptr<RHI::ITexture> m_SceneDepth;   // the scene's depth, only when it is drawn smaller than the picture
        std::shared_ptr<RHI::ITexture> m_ToneMapped;   // FXAA only: the finished picture before its edges are smoothed
        std::shared_ptr<RHI::ITexture> m_Ambient;      // ambient occlusion only: the light from all around, besides the scene
        std::unique_ptr<TemporalState> m_Temporal;     // temporal anti-aliasing only: what is kept from picture to picture
        std::optional<AntiAliasing>    m_AntiAliasing;
        bool          m_Cut = false;
        const Scene*  m_LastScene = nullptr;           // of the last picture: compared only, never followed
        const Camera* m_LastCamera = nullptr;
        uint32_t      m_LastCuts = 0;
        std::unique_ptr<ExposureState> m_Exposure;     // automatic exposure only: what the eye is used to
        std::optional<float>           m_FixedExposure;

        float m_Clear[4] = { 0.01f, 0.01f, 0.01f, 1.0f };   // linear light: a very dark grey
        RenderStatistics m_Stats;
        std::vector<Highlight> m_Highlights;
        std::vector<HighlightedThing> m_HighlightedThings;
        OutlineSettings m_Outline;
        std::vector<DrawnLines> m_Lines;
        std::shared_ptr<const ScreenDrawList> m_Screen;
        ScreenCover m_Cover;
        std::vector<uint32_t> m_Hidden;
        bool m_ForLight = false;
    };
}
