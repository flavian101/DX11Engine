#pragma once
#include "Impostor.h"
#include "../Core/FrameContext.h"
#include <memory>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // ImpostorSystem: takes the pictures of the things that are drawn as pictures of themselves from far away, and keeps them.
    //
    //   Find     (SceneExtraction, for every model that is scattered) what it knows of a thing. A thing is its parts: the same meshes with
    //            other materials are another thing.
    //   Want     it is far away somewhere and worth it: its pictures are to be taken.
    //   Update   once a frame, before the scene is drawn: a few of the views that are still missing (kViewsPerFrame), so no frame is long. Until
    //            all are there the thing is drawn as its mesh.
    //
    // Nothing is saved: the pictures are made from the mesh and its materials in less time than files would take to read, and are never older
    // than those. A material that changes: the mesh is drawn again at once, and when nothing has changed for a moment, new pictures are taken.
    // What nobody asked for in a while is let go.
    // ==================================================================
    class ImpostorSystem : public ImpostorSource
    {
    public:
        static constexpr uint32_t kViewsPerFrame = 10;           // a tenth of a thing
        static constexpr uint64_t kTrianglesPerFrame = 1500000;  // fewer views when they have more than this (never less than one)
        static constexpr uint32_t kSettleFrames = 10;
        static constexpr uint32_t kForgetFrames = 600;
        static constexpr uint32_t kMostThings = 20;              // more things than that stay meshes
        static constexpr float    kMegabytes = 19.5f;            // of the pictures of one

        bool Initialize(RenderServices& services);
        void Shutdown();
        void Forget() { m_Things.clear(); }                       // all pictures are taken again (the graphics card was reset)

        const Impostor* Find(const std::vector<ImpostorPart>& parts) override;
        void Want(const Impostor& impostor) override;
        void Update(FrameContext& ctx);

        // Things whose pictures are wanted and not there yet (without those there is no room for), and how many have theirs.
        uint32_t Pending() const;
        uint32_t Ready() const;

        // Could pictures show it as it is? Not what one sees through or into, what glows or moves, or is drawn in a way of its own.
        static bool Suits(const ImpostorPart& part);
        // The cylinder that holds it.
        static ImpostorMath::Shape ShapeOf(const std::vector<ImpostorPart>& parts);

    private:
        struct Thing : Impostor
        {
            std::vector<ImpostorPart> parts;                     // (kept: no other mesh can get their address while they are here)
            uint64_t look = 0;                                   // of the materials, when it was last found
            bool suits = false;
            bool wanted = false;
            bool failed = false;                                 // its textures or shaders could not be made: it stays a mesh
            uint32_t views = 0;                                  // taken so far
            uint32_t changedAt = 0, seenAt = 0;                  // frames
        };

        void Judge(Thing& thing);
        // Are the shaders there that its pictures are taken with, and those that draw them afterwards? Asking has them made.
        bool ShadersReady(const Thing& thing, bool ambient) const;
        bool MakeSheets(Thing& thing);
        bool MakeTargets();
        bool TakeView(FrameContext& ctx, Thing& thing, uint32_t view);
        uint64_t TrianglesOf(const Thing& thing) const;
        uint32_t LodFor(const Thing& thing, const ImpostorPart& part) const;

        RenderServices* m_Services = nullptr;
        std::unordered_map<uint64_t, std::unique_ptr<Thing>> m_Things;
        std::shared_ptr<Mesh> m_Card;
        std::shared_ptr<RHI::IBuffer> m_FrameCB, m_DrawCB, m_PackCB, m_Instances;
        std::shared_ptr<RHI::ITexture> m_Colour, m_Shape, m_Surface, m_Depth;    // one view, too large; let go when nothing is wanted
        uint32_t m_Frame = 0;
    };
}
