#pragma once
#include "scene/rock/Rock.h"
#include "scene/Scene.h"
#include <memory>
#include <string>

namespace DXEngine
{
    class Material;
    namespace RHI { class IGraphicsDevice; }

    // What the mesh of a rock was built from: worked out, never saved.
    struct RockRuntime
    {
        std::shared_ptr<const RockSurface> base;          // the shape before sculpting
        std::shared_ptr<const RockSurface> surface;       // with the sculpt: what is drawn, and what a brush works on
        RockShape shape;
        RockLook look;
        uint32_t sculptVersion = 0;
        bool built = false;

        RockRuntime ForCopy() const { return *this; }         // (nothing in it is ever written to: a duplicate need not make its stone again)
    };

    // ------------------------------------------------------------------
    // Rock: a stone made from settings and sculpted (Rock.h). The entity's MeshRenderer draws it: its mesh is built from this component
    // (RockSystem, in WorldSystems) and never saved; its materials are ordinary ones, saved with the scene. Rock mode edits it.
    // ------------------------------------------------------------------
    struct RockComponent
    {
        using Runtime = RockRuntime;

        RockShape shape;
        RockLook look;
        RockSculpt sculpt;
        std::string preset;              // the preset it was started from (shown in the editor; nothing depends on it)
        // The rock file (.dxrock, RockAsset) this rock is: a scene loads the stone from it, and Rock mode writes edits back to it (then every
        // terrain that scatters the file shows them). Empty: the rock is this entity's own. The scene keeps a copy, used when the file is gone.
        std::string asset;
        bool assetMissing = false;       // it could not be read when the rock was loaded: tried again when the scene is opened, or asked for ("Load again")
    };

    namespace RockSystem
    {
        // Builds the mesh of every rock whose shape, sculpt or look changed (and gives a rock without a renderer one). True when one was.
        bool Update(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // One rock, now (a brush stroke shows each dab at once). True when its mesh was built again.
        bool Build(Entity rock, const std::shared_ptr<RHI::IGraphicsDevice>& device);

        // Before 'alive' is replaced by a copy of itself read from text (undo, redo, leaving the game: SceneSnapshot), its built rocks
        // are kept: the next Update gives each rock of the new scene that has the same stone (shape, look and sculpt: the same entity
        // first, then any) the mesh already made, instead of making it again (a tenth of a second or more a rock). What is not taken
        // is let go by that Update.
        void KeepBuilt(Scene& alive);
        size_t KeptCount(const Scene& scene);           // (tests) rocks kept for 'scene', not yet taken

        // The material a new rock is drawn with: white (the rock's colours are in its mesh), rough.
        std::shared_ptr<Material> NewMaterial();

        // A rock entity from a preset (Rocks::Presets: "Boulder" ...; another name: a boulder), its mesh built. 'seed' 0 keeps the preset's.
        Entity Create(Scene& scene, const std::shared_ptr<RHI::IGraphicsDevice>& device, const std::string& preset = "Boulder",
                      uint32_t seed = 0, Entity parent = Entity());
    }
}
