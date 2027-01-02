#pragma once
#include "scene/SceneIndex.h"
#include "scene/ViewVolume.h"
#include "scene/terrain/TerrainQuadtree.h"
#include "renderer/Systems/WavesGpu.h"
#include "../Impostors/Impostor.h"
#include <deque>
#include <functional>
#include "../Core/RenderTypes.h"
#include "../Core/SeeThrough.h"
#include <DirectXCollision.h>
#include <DirectXMath.h>
#include <memory>
#include <unordered_map>
#include <vector>

namespace DXEngine
{
    class Scene;
    class Material;
    class MeshResource;
    class MotionHistory;
    struct FoliageModel;
    struct FoliagePart;
    class ImpostorSource;
    struct WaterWavesComponent;
    struct WaterWavesRuntime;

    // What extraction needs to know about the camera (plain data: no Camera class, so it is testable).
    struct ExtractionCamera
    {
        DirectX::XMFLOAT4X4 view;
        DirectX::XMFLOAT4X4 projection;
        DirectX::XMFLOAT3   position;
        float               viewportHeight = 0.0f;   // pixels; 0 = not known
    };

    struct ExtractionConfig
    {
        bool  frustumCulling = true;
        float boundsMargin   = 1.05f;   // safety margin on bounding spheres
        // Mesh levels of detail (MeshResource::GenerateLods): an object is drawn from its coarsest level whose error stays within this
        // many PIXELS on screen, the way the terrain is. 0 = always level 0. Needs the viewport height (ExtractionCamera).
        float meshLodPixels = 1.0f;
        int   lodBias = 0;                 // added to every object's level (+1 = everything one coarser); objects add their own bias
        int   forcedLod = -1;              // >= 0: every mesh at this level (its last when it has fewer), to look at a level
        bool  lodFrozen = false;           // the levels are chosen from 'lodFrozenAt', not from the camera: fly around a choice
        DirectX::XMFLOAT3 lodFrozenAt = { 0.0f, 0.0f, 0.0f };
        // An object whose bounding sphere covers less than this share of the screen's height is not drawn at all (0 = never). Its
        // shadow stays: a small rock far away still darkens the ground under it.
        float minScreenSize = 0.0f;
        // Scattered things in the depth pre-pass. Off: plants are drawn once, by the colour pass with the usual depth test, behind the ground the
        // pre-pass laid down. (Thousands of small instances cost their vertices twice in the pre-pass and save little shading.)
        bool foliageDepthPrepass = false;
        // Terrain detail: how far the finest level of the terrain's quadtree reaches, in patches (32 samples each): 4 = 128 m on a 1 m
        // grid. Each coarser level reaches twice as far. More = finer ground further out (and more triangles).
        float terrainDetail = 4.0f;
        // Scattered things far away as pictures of themselves (SetImpostors, renderer/Impostors), from where one pixel of the picture is no
        // larger than this many pixels of the screen. An item can say no, or from how far (ScatterItem).
        bool  impostors = true;
        float impostorPixels = 1.0f;
        // ... when it is worth it: a thing whose mesh has fewer triangles than this out there is drawn quicker as it is, and the pictures take
        // memory, so there have to be some triangles to save by them in the view.
        uint32_t impostorTriangles = 100;
        uint32_t impostorWorth = 20000;
        // Debug: each level drawn with a material of its own colour, lodColours[level] (the last for deeper levels). Empty = off.
        std::vector<std::shared_ptr<Material>> lodColours;
    };

    // ==================================================================
    // SceneExtraction: Scene -> BatchQueue. Replaces CullingSystem + RenderBatcher, which worked on a flat list of
    // Models submitted every frame. This reads the persistent Scene:
    //
    //   for every entity with Transform + MeshRenderer that may be in view (SceneIndex: the others are not even looked at):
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
        // The entities whose meshes are also listed in BatchQueue::highlighted (entity id -> style), for the view being extracted;
        // null = none. The map belongs to the caller and must live until Extract returns.
        void SetHighlights(const std::unordered_map<uint32_t, HighlightStyle>* highlights) { m_Highlights = highlights; }
        // Scattered things listed in BatchQueue::highlighted as well, on the same terms.
        void SetHighlightedThings(const std::vector<HighlightedThing>* things) { m_HighlightedThings = things; }
        // Entities to leave out of Extract and ExtractShadowCasters (see HiddenSet); null = none. The caller's, as SetHighlights.
        void SetHidden(const HiddenSet* hidden) { m_Hidden = hidden; }
        // Where the view's objects were in its last picture: Extract notes where they are now and lists those that moved (BatchQueue::moved). Null =
        // nobody asks. The caller's; what it says of poses must live until the picture is drawn.
        void SetMotion(MotionHistory* motion) { m_Motion = motion; }
        // Who has pictures of things (see ExtractionConfig::impostors): Extract asks for those it would draw. Null = every thing is drawn as its mesh.
        void SetImpostors(ImpostorSource* impostors) { m_Impostors = impostors; }
        template<typename Id> bool IsHidden(Id e) const { return m_Hidden && m_Hidden->count(static_cast<uint32_t>(e)) != 0; }   // (an entt::entity)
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
        // 'among' (when given): of the meshes only those, which are the ones that may reach a shadow view (SceneIndex::Find). 'places' (when asked for): where in
        // the index each caster stands, kNoPlace for one that is no entity's mesh (ground, plants), which 'among' says nothing about.
        static constexpr uint32_t kNoPlace = UINT32_MAX;
        void ExtractShadowCasters(Scene& scene, std::vector<ShadowCaster>& items, std::vector<DirectX::BoundingSphere>& bounds,
                                  const ExtractionCamera* camera = nullptr, const FoundInScene* among = nullptr, std::vector<uint32_t>* places = nullptr) const;

        // One way in which something in the scene can be drawn: what decides its shaders.
        struct Look
        {
            const Mesh& mesh;
            const Material& material;
            bool casts = false, moves = false;       // it may throw a shadow; it is an object, which may move
            bool holes = false;                      // ... and leaves out the holes of the material's picture then (ShadowCaster::CutoutMaterial)
            bool ripples = false, waves = false;     // as in a DrawItem
            bool impostor = false, givesWay = false;
            bool bake = false;                       // not drawn: its picture is taken (ImpostorSystem)
        };
        // Everything there is, wherever the camera looks, also what is not shown now: the same ones many times over, in no order. After an Extract of
        // the scene (that hands the ground its pictures); SetImpostors must still be set.
        void EachLook(Scene& scene, const std::function<void(const Look&)>& use) const;

        // What the camera sees, in the world: a frustum, or the box of an orthographic one.
        static ViewVolume BuildFrustum(const ExtractionCamera& camera);

        // The level of detail 'mesh' is drawn at: the coarsest whose error, scaled by 'worldScale' (the largest axis scale of its matrix) and
        // seen 'distance' metres away, covers at most config.meshLodPixels; then config.lodBias and 'bias' are added, and the result is
        // clamped to the levels the mesh has. config.forcedLod overrides it all.
        // The coarsest level from 'from' on that is nowhere further than 'allowed' (in the mesh's own units) from the full one.
        static uint32_t CoarsestLod(const Mesh& mesh, uint32_t from, float allowed);
        static uint32_t SelectLod(const MeshResource& mesh, float worldScale, float distance, const ExtractionCamera& camera,
                                  const ExtractionConfig& config, int bias = 0);
        // How many pixels of the screen's height one metre covers at 'distance' (0 when the viewport height is not known).
        static float PixelsPerMetre(const ExtractionCamera& camera, float distance);

    private:
        // Two parts of Extract, in files of their own: the ground with its cliffs, and what the Scatters placed.
        void AddTerrain(Scene& scene, const ExtractionCamera& camera, const ViewVolume& frustum, BatchQueue& out, RenderStatistics& stats) const;
        void AddScattered(Scene& scene, const ExtractionCamera& camera, const ViewVolume& frustum, BatchQueue& out, RenderStatistics& stats) const;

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
            uint32_t                                lod;
            bool                                    receivesShadows;
            const RippleDraw*                       ripples = nullptr;  // DrawItem::ripples
        };
        struct SeeThroughCandidate : Candidate
        {
            SeeThrough::Place place;
            const WaterWavesComponent* waves = nullptr;     // a lake or a sea whose surface goes up and down
            const WaterWavesRuntime* wavesNow = nullptr;   // (and how it goes now, with it)
            int scattered = -1;                 // a tile of a scatter: its draw is made already (m_ScatteredSeeThrough)
        };
        struct CasterCandidate
        {
            ShadowCaster             caster;
            DirectX::BoundingSphere  sphere;
            int                      cull;        // RHI::CullMode as an int (sort key)
            const Material*          cutout = nullptr;   // the caster's material when it is a cut-out (sort key: one run per picture)
            uint32_t                 order;       // original position: keeps the sort deterministic
            uint32_t                 place = kNoPlace;       // in the index
        };

        ExtractionConfig m_Config;
        const std::unordered_map<uint32_t, HighlightStyle>* m_Highlights = nullptr;
        const std::vector<HighlightedThing>* m_HighlightedThings = nullptr;
        const HiddenSet* m_Hidden = nullptr;
        MotionHistory* m_Motion = nullptr;
        ImpostorSource* m_Impostors = nullptr;

        // Scratch memory reused every call so extraction allocates nothing after warm-up. Not state: Extract and
        // ExtractShadowCasters fully rewrite them, which is why this class must not be called from two threads at once.
        mutable FoundInScene                 m_FoundScratch;             // what may be in view, and who that is
        mutable std::vector<entt::entity>    m_EntityScratch;
        mutable std::vector<uint32_t>        m_PlaceOfScratch;
        mutable std::vector<Candidate>       m_OpaqueScratch;
        mutable std::vector<SeeThroughCandidate> m_TransparentScratch;
        mutable std::vector<SeeThrough::Place*>  m_PlaceScratch;
        mutable std::vector<DrawItem>            m_ScatteredSeeThrough;
        mutable std::vector<CasterCandidate> m_CasterScratch;
        struct FoliageTile
        {
            const std::vector<DirectX::XMFLOAT4X4>* matrices;
            float    distance;
            uint32_t start;                     // where its instances begin, counted from the model's first
            const DirectX::BoundingBox* box;    // in the world
        };
        mutable std::vector<FoliageTile>     m_TileScratch;
        // One model scattered over something (ForEachScattered): one piece of code finds them, for drawing and for their shadows.
        struct Scattered
        {
            DirectX::XMFLOAT4X4 world{};        // of what it stands on: the tiles' matrices are within that
            const FoliageModel* model = nullptr;
            const std::vector<std::shared_ptr<Material>>* own = nullptr;     // materials in place of the model's, by slot; null = none
            bool  shape = false;                // the built-in shape stands for a model that is not there
            float largest = 1.0f;               // the largest size one grows to
            float viewDistance = 0.0f;
            bool  impostor = true;              // ScatterItem::impostor, and from how far (0 = by itself)
            float impostorFrom = 0.0f;
            bool  receivesShadows = true, castsShadows = true;
            const std::shared_ptr<Material>& MaterialOf(const FoliagePart& part) const;
        };
        struct ScatteredTile { const std::vector<DirectX::XMFLOAT4X4>* matrices; DirectX::BoundingBox box; };       // the box in the world, models included
        template<typename Use> void ForEachScattered(Scene& scene, Use&& use) const;
        mutable std::vector<ScatteredTile>   m_ScatteredScratch;
        struct MarkedInstance { const std::vector<DirectX::XMFLOAT4X4>* matrices; uint32_t index; HighlightStyle style; };
        mutable std::vector<MarkedInstance>  m_MarkedScratch;       // the highlighted things of this view: which matrix of which tile
        // The GPU terrain: what each of this view's terrain draws (and casters) points at. Cleared by Extract; a deque so a pointer stays
        // put while more are added. And the nodes of one terrain, reused.
        mutable std::deque<TerrainPatchDraw>        m_PatchDraws;
        mutable std::vector<TerrainQuadtree::Node>  m_NodeScratch;
        // The same for lakes and seas with waves
        mutable std::deque<WaveDraw>                m_WaveDraws;
        mutable std::vector<WaveGrid::Node>         m_WaveNodeScratch;
        mutable std::vector<uint32_t>        m_TileLods;
        // Where the things of one model stop being drawn as their mesh.
        struct Handover
        {
            const Impostor* impostor = nullptr;     // null: they never do
            float from = 0.0f, to = 0.0f;           // metres from the eye: only the mesh, both in part, only the picture
            DirectX::XMFLOAT3 eye{ 0, 0, 0 };
        };
        Handover HandoverOf(const Scattered& s, const ExtractionCamera& camera) const;
        mutable std::vector<ImpostorPart>    m_ImpostorParts;
        mutable std::vector<InstanceGPU>     m_FarScratch, m_BetweenScratch;      // the ones drawn as pictures, and those that are drawn as both
        mutable std::deque<ImpostorDraw>     m_ColouredImpostors;                 // in the view that shows the levels of detail
    };
}
