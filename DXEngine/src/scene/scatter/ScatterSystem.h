#pragma once
// ============================================================================
// ScatterSystem (in WorldSystems): keeps what every Scatter places in step with its settings and its surfaces. Once a frame it looks whether
// anything a Scatter depends on changed (cheaply) and, if so, has it worked out again on a worker (ScatterGenerator). The frame never
// waits for that: until it is done the last result is drawn, moved along with its surfaces. While work is under way changes gather, and the
// next piece of work takes them all, so dragging a slider or sculpting the ground shows as fast as the machine can follow.
//
// World matrices must be current. Call it after the water and the rocks were built.
// ============================================================================
#include "scene/scatter/ScatterComponent.h"
#include "scene/Scene.h"
#include <memory>
#include <string>

namespace DXEngine
{
    namespace RHI { class IGraphicsDevice; }

    namespace ScatterSystem
    {
        // 'shapes': the built-in models, made from 'device' the first time one is needed and kept by the caller (as FoliageSystem).
        void Update(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        // Updates until everything stands as its settings say, waiting for the work (tests; a picture that must be complete).
        void Finish(Scene& scene, std::shared_ptr<const FoliageModels>& shapes, const std::shared_ptr<RHI::IGraphicsDevice>& device);
        void Finish(Scene& scene);                       // without a GPU

        // Whether an entity itself has something to stand on: a terrain, or a mesh that is not animated, water or the sky.
        bool IsSurface(Entity entity);
        // Whether it or anything below it has.
        bool HasSurface(Scene& scene, Entity entity);

        // Before 'alive' is replaced by a copy of itself read from text (undo, leaving the game: SceneSnapshot): what its Scatters placed, and
        // their models, are kept for the same entities of the new scene, which then only work out what differs.
        void KeepBuilt(Scene& alive);
        size_t KeptCount(const Scene& scene);            // (tests)
        // While such a copy is read: the model a Scatter of the scene before drew for this file and shape, or null.
        std::shared_ptr<const FoliageModel> KeptModel(const std::string& model, const std::string& shape);

        // The file 'path' is this model from now on (a rock file was edited): every variant that names it. How many did.
        size_t ReplaceModel(Scene& scene, const std::string& path, const std::shared_ptr<const FoliageModel>& model);
    }
}
