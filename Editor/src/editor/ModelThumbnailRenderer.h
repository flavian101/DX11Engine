#pragma once
#include "assets/ThumbnailImage.h"
#include "renderer/Core/RenderView.h"
#include "scene/Scene.h"
#include <memory>

namespace DXEngine
{
    class Camera;
    class Material;
    class Mesh;
    class ModelAsset;
    class Renderer;
    namespace RHI { class ITexture; }

    // ==================================================================
    // ModelThumbnailRenderer: a picture of an imported model, drawn by the engine's own renderer.
    //
    // It keeps a small PRIVATE scene (a key light, a fill light, a back light) and a RenderView of its own. Render() puts the model
    // into that scene, aims a camera at its bounds from the front, a little to the side and above, draws one frame into the view's
    // texture, reads the pixels back and takes the model out again. The editor's scene is never touched, so a thumbnail can be
    // made at any moment (the same way the View 2 panel draws inside the UI pass).
    //
    // Cost: one frame and one GPU read-back (a stall) per call, about a millisecond for a small model. The Content Browser makes at
    // most one per frame. Materials are the model's own, so a thumbnail looks like the model does in the viewport (the renderer's
    // exposure and ambient settings apply to it too).
    // ==================================================================
    class ModelThumbnailRenderer
    {
    public:
        ModelThumbnailRenderer();
        ~ModelThumbnailRenderer();
        ModelThumbnailRenderer(const ModelThumbnailRenderer&) = delete;
        ModelThumbnailRenderer& operator=(const ModelThumbnailRenderer&) = delete;

        // 'size' x 'size' RGBA8, alpha 255. False (nothing written) when 'renderer' is null, the asset is empty or the read-back fails.
        // (Always the same renderer: the view is one of its.)
        bool Render(Renderer* renderer, const std::shared_ptr<ModelAsset>& asset, int size, Assets::Pixels8& out);

        // The same of a material, on a ball.
        bool Render(Renderer* renderer, const std::shared_ptr<Material>& material, int size, Assets::Pixels8& out);

        // The ball as it is now, turned by so many radians, for a picture that is shown every frame: nothing is read back. Null: no renderer.
        // The texture is this object's, and is another one after the next call with another size.
        RHI::ITexture* Live(Renderer* renderer, const std::shared_ptr<Material>& material, int size, float turn);

        // Gives the view's textures back (the browser is closed or the renderer is going away).
        void Release();

    private:
        void BuildScene();
        Entity Ball(Renderer& renderer, const std::shared_ptr<Material>& material);
        bool Draw(Renderer& renderer, Entity root, int size);                    // into the view; 'root' and what is below it are gone afterwards
        bool Take(Renderer& renderer, Entity root, int size, Assets::Pixels8& out);

        Scene                       m_Scene;
        std::unique_ptr<RenderView> m_View;
        std::shared_ptr<Camera>     m_Camera;
        std::shared_ptr<Mesh>       m_Ball;
        bool                        m_Built = false;
    };
}
