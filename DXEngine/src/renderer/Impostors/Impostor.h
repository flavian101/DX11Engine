#pragma once
#include "ImpostorMath.h"
#include "renderer/ConstantBufferTypes.h"
#include <memory>
#include <vector>

namespace DXEngine
{
    class Material;
    class Mesh;
    namespace RHI { class ITexture; }

    // One part of a thing: a mesh with a material, and where it is within the thing.
    struct ImpostorPart
    {
        std::shared_ptr<Mesh> mesh;
        std::shared_ptr<Material> material;
        uint32_t submesh = 0;
        DirectX::XMFLOAT4X4 local{ 1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1 };
    };

    // What a draw of impostors reads (DrawItem::impostor, MeshDrawer::BindImpostor): the three sheets of pictures and where the thing is in them.
    struct ImpostorDraw
    {
        ImpostorConstants constants;
        std::shared_ptr<RHI::ITexture> colour;           // rgb the base colour, a how much of the pixel is covered (rgb is multiplied by it)
        std::shared_ptr<RHI::ITexture> shape;            // rgb the normal, a the depth (both multiplied by that, too)
        std::shared_ptr<RHI::ITexture> surface;          // roughness, metallic, occlusion, light let through; half as large
    };

    // A thing that is drawn as a picture of itself from far away.
    struct Impostor
    {
        ImpostorMath::Shape shape;
        bool ready = false;                              // the pictures are there: 'draw' may be drawn
        ImpostorDraw draw;
        std::shared_ptr<Material> material;              // how the picture is drawn, and what is the same all over it
        std::shared_ptr<Mesh> card;                      // the square it is drawn on
    };

    // Who has the pictures. (SceneExtraction asks; ImpostorSystem answers, or a test.)
    class ImpostorSource
    {
    public:
        virtual ~ImpostorSource() = default;
        // The impostor of the thing made of 'parts'; null when a picture could not show what it looks like (glass, something that glows ...).
        // Good until the next picture is drawn. Asking makes no pictures: Want does, over the next few frames.
        virtual const Impostor* Find(const std::vector<ImpostorPart>& parts) = 0;
        virtual void Want(const Impostor& impostor) = 0;
    };
}
