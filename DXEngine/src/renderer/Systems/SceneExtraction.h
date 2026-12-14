#pragma once
#include "../Core/RenderTypes.h"
#include <DirectXCollision.h>
#include <DirectXMath.h>

namespace DXEngine
{
    class Scene;

    // What extraction needs to know about the camera (plain data: no Camera class, so it is testable).
    struct ExtractionCamera
    {
        DirectX::XMFLOAT4X4 view;
        DirectX::XMFLOAT4X4 projection;
        DirectX::XMFLOAT3   position;
        float               viewportHeight = 0.0f;   // pixels; 0 = not known: terrain is then drawn in full detail
    };

    struct ExtractionConfig
    {
        bool  frustumCulling = true;
        float boundsMargin   = 1.05f;   // safety margin on bounding spheres
        // Terrain level of detail: a chunk is drawn from its coarsest mesh that is at most this many PIXELS off the full one on screen.
        // 0 = always every sample.
        float terrainLodPixels = 2.0f;
    };

    // ==================================================================
    // SceneExtraction: Scene -> BatchQueue. Replaces CullingSystem + RenderBatcher, which worked on a flat list of
    // Models submitted every frame. This reads the persistent Scene:
    //
    //   for every entity with Transform + MeshRenderer:
    //     skip if hidden / mesh invalid,  frustum-cull by world bounding sphere,
    //     resolve one material per submesh, route to background / opaque / transparent,
    //     sort (opaque by material, mesh, submesh, then near-to-far; transparent far-to-near),
    //     merge identical opaque static draws into ONE instanced DrawItem (see BatchQueue::instances).
    //
    // Requires TransformSystem::Update to have run this frame (it uses TransformComponent::world).
    // ==================================================================
    class SceneExtraction
    {
    public:
        void SetConfig(const ExtractionConfig& config) { m_Config = config; }
        const ExtractionConfig& GetConfig() const { return m_Config; }

        // out.opaque holds DRAWS: N identical objects are one DrawItem with instanceCount N. stats.objectsSubmitted /
        // objectsCulled still count objects. Sorting works on small records of raw pointers, and a DrawItem (two
        // shared_ptr copies) is made once per DRAW, not once per object.
        void Extract(Scene& scene, const ExtractionCamera& camera, BatchQueue& out, RenderStatistics& stats) const;

        // Every opaque mesh that casts a shadow, with its world bounding sphere (items[i] <-> bounds[i], margin included).
        // NOT culled against the camera: an object behind the camera or outside the view still throws a shadow into it, so
        // the shadow planner culls these per light view instead. Transparent materials and the sky never cast.
        // Both vectors are cleared first (capacity kept) and sorted by (mesh, submesh, cull mode) so the shadow pass binds
        // each mesh once and ShadowPlanner can merge neighbours into instanced draws. A caster does not own its mesh and
        // material: the scene does, and they stay alive for the frame.
        // 'camera' is the view the shadows are seen in: terrain casts with the same level of detail it is drawn with there (a different
        // surface would shadow itself). Without one it casts in full detail.
        void ExtractShadowCasters(Scene& scene, std::vector<ShadowCaster>& items, std::vector<DirectX::BoundingSphere>& bounds,
                                  const ExtractionCamera* camera = nullptr) const;

        static DirectX::BoundingFrustum BuildFrustum(const ExtractionCamera& camera);

    private:
        // One object x submesh that passed culling, before it becomes (part of) a DrawItem. Raw pointers into the
        // components, valid during Extract only: sorting these moves ~100 bytes and touches no reference count.
        struct Candidate
        {
            const std::shared_ptr<Mesh>*            mesh;
            const std::shared_ptr<Material>*        material;
            const std::vector<DirectX::XMFLOAT4X4>* bones;      // null unless skinned
            DirectX::XMFLOAT4X4                     world;
            float                                   distance;
            uint32_t                                submesh;
            bool                                    receivesShadows;
        };
        struct CasterCandidate
        {
            ShadowCaster             caster;
            DirectX::BoundingSphere  sphere;
            int                      cull;        // RHI::CullMode as an int (sort key)
            const Material*          cutout = nullptr;   // the caster's material when it is a cut-out (sort key: one run per picture)
            uint32_t                 order;       // original position: keeps the sort deterministic
        };

        ExtractionConfig m_Config;

        // Scratch memory reused every call so extraction allocates nothing after warm-up. Not state: Extract and
        // ExtractShadowCasters fully rewrite them, which is why this class must not be called from two threads at once.
        mutable std::vector<Candidate>       m_OpaqueScratch;
        mutable std::vector<Candidate>       m_TransparentScratch;
        mutable std::vector<CasterCandidate> m_CasterScratch;
    };
}
