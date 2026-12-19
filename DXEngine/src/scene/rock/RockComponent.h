#pragma once
#include "scene/rock/Rock.h"
#include "scene/Scene.h"
#include <memory>
#include <string>

namespace DXEngine
{
    class Material;
    namespace RHI { class IGraphicsDevice; }

    // ------------------------------------------------------------------
    // Rock: a stone made from settings and sculpted (Rock.h). The entity's MeshRenderer draws it: its mesh is built from this component
    // (RockSystem, in WorldSystems) and never saved; its materials are ordinary ones, saved with the scene. Rock mode edits it.
    // ------------------------------------------------------------------
    struct RockComponent
    {
        RockShape shape;
        RockLook look;
        RockSculpt sculpt;
        std::string preset;              // the preset it was started from (shown in the editor; nothing depends on it)
        // The rock file (.dxrock, RockAsset) this rock is: a scene loads the stone from it, and Rock mode writes edits back to it (then every
        // terrain that scatters the file shows them). Empty: the rock is this entity's own. The scene keeps a copy, used when the file is gone.
        std::string asset;

        // Worked out, never saved: what the mesh was built from.
        struct Runtime
        {
            std::shared_ptr<const RockSurface> base;          // the shape before sculpting
            std::shared_ptr<const RockSurface> surface;       // with the sculpt: what is drawn, and what a brush works on
            RockShape shape;
            RockLook look;
            uint32_t sculptVersion = 0;
            bool built = false;
        } runtime;
    };

    namespace RockSystem
    {
        // Builds the mesh of every rock whose shape, sculpt or look changed (and gives a rock without a renderer one). True when one was.
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // One rock, now (a brush stroke shows each dab at once). True when its mesh was built again.
        bool Build(Entity rock, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // The material a new rock is drawn with: white (the rock's colours are in its mesh), rough.
        std::shared_ptr<Material> NewMaterial();

        // A rock entity from a preset (Rocks::Presets: "Boulder" ...; another name: a boulder), its mesh built. 'seed' 0 keeps the preset's.
        Entity Create(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& preset = "Boulder",
                      uint32_t seed = 0, Entity parent = Entity());
    }
}
