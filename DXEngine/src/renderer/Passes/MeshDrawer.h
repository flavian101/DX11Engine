#pragma once
#include "../Core/FrameContext.h"
#include "../Core/RenderTypes.h"
#include "RHI/GraphicsTypes.h"   // RHI::CullMode
#include <DirectXMath.h>
#include <memory>

namespace DXEngine
{
    class Mesh;
    class MeshBuffers;
    class Material;
    class ShaderProgram;
    namespace RHI { class IBuffer; class IPipeline; }

    // ==================================================================
    // MeshDrawer: "how ONE mesh gets drawn". Used by ForwardPass (x3), DepthPrepass and ShadowPass.
    //
    //  Pass   = WHERE and WHEN to draw   (which targets, which list, which order)
    //  Drawer = HOW to draw one item     (pipeline, material, transform, geometry)
    //
    // Binding contract with the HLSL (common.hlsli):
    //   b0 TransformBuffer (View, Projection, ViewProjection, CameraPosition, Time): PER PASS, uploaded when the pass
    //      begins (the shadow pass: once per view). Nothing in it depends on the object being drawn.
    //   b8 DrawBuffer (InstanceBase, ReceiveShadows): PER DRAW, 16 bytes, the only constant data uploaded per draw call
    //   b1 BoneMatrices      b2 Material      b3 SceneLights      b5 ShadowData      s0 sampler   s1 shadow sampler
    //   t0..t31 material textures (index == TextureSlot value)
    //   t32.. engine-wide: lights, clusters, shadow atlas (t35) + shadow views (t36)
    //   b11 TerrainPatchBuffer, t45 terrain heights (vertex stage), t46 terrain holes: a GPU terrain draw only (DrawItem::terrainPatch)
    //   b11 ImpostorData, t70..t72 the pictures: things far away drawn as pictures of themselves only (DrawItem::impostor)
    //   b13 WaterRipples, t64 waterRipples: water with rings on it only (DrawItem::ripples)
    //   b11 WaterWaves, t65 waterBed: water with waves only (DrawItem::waves), both stages
    //   t66 windRipples, t67 waterDetail, s3 waterSampler: a Water material (BindMaterial); t68 fallImage, s3: a Waterfall
    //   t37 Instances (vertex stage): the world matrix of every object drawn. Every draw is an INSTANCED draw
    //       (instanceCount >= 1): the vertex shader reads Instances[InstanceBase + SV_InstanceID].
    //
    // The same drawer also draws shadow CASTERS (BeginDepthPass / DrawDepth): depth only, through the shadow caster
    // vertex shader, with the light's view-projection standing in for the camera. And the depth PRE-pass (BeginPrepass /
    // DrawPrepass): depth only with the camera, through the same vertex shader the colour pass uses.
    // ==================================================================
    class MeshDrawer
    {
    public:
        bool Initialize(FrameContext& ctx);          // create the shared constant buffers
        void BeginPass(FrameContext& ctx);           // per-pass state: camera matrices, sampler, lights
        // What the lights, their shadows, the sky and the probes are read from, for another stage than the pixel shader (which BeginPass gives them).
        void BindLights(FrameContext& ctx, RHI::ShaderStage stage);
        void UnbindLights(RHI::ShaderStage stage);

        void Draw(FrameContext& ctx, const DrawItem& item);                       // 3D item: all its instances in one draw
        // Only the solid pixels of a blended item, with their depth (nothing when its material has none: Material::HasSolidPart). The Draw
        // that follows lays the rest over the picture: where the solid ones are, its depth test finds them.
        void DrawSolidPart(FrameContext& ctx, const DrawItem& item);

        // ---- depth pre-pass: the opaque items once, depth only, through the colour pass's own vertex shaders ----
        // BeginPrepass binds what those vertex shaders read (b0 with the CAMERA's matrices, b1 bones): no material, no light.
        // DrawPrepass returns true when the item was drawn; the pass then marks it, and only then does the colour pass
        // rely on the depth buffer for that item.
        // 'steady': without the jitter of the temporal anti-aliasing (FrameContext::jitter), for what is drawn over the finished picture.
        void BeginPrepass(FrameContext& ctx, bool steady = false);
        bool DrawPrepass(FrameContext& ctx, const DrawItem& item);
        // After BeginPrepass: draws 'item' with the colour pass's vertex shader and the pixel shader of 'mask' (SelectionOutlinePass), depth
        // tested against the scene or not (ResourceCache::GetHighlightMaskPipeline). True when something was drawn.
        bool DrawHighlightMask(FrameContext& ctx, const DrawItem& item, const std::shared_ptr<ShaderProgram>& mask, bool depthTested);

        // ---- MotionPass: an object that moved, with where it was (BatchQueue::moved; the pass binds its b6 itself) ----
        void BeginMotion(FrameContext& ctx) { BeginPrepass(ctx); }
        bool DrawMotion(FrameContext& ctx, const DrawItem& item);

        // ---- shadow pass: depth-only drawing ----
        // BeginDepthPass binds only what the caster shader reads (b0, b1). depthBias / slopeBias are the rasterizer's.
        // SetDepthViewProj changes the "camera" between views: it is the light's world -> clip matrix.
        // BeginDepthPass binds the SHADOW instance buffer (ctx.shadows.instanceBuffer) instead of the scene's.
        void BeginDepthPass(FrameContext& ctx, int32_t depthBias, float slopeBias);
        void SetDepthViewProj(const DirectX::XMFLOAT4X4& lightViewProj);          // uploads b0 for the next view
        // Draws `instanceCount` casters whose matrices are consecutive in ctx.shadows.instances from `firstInstance`;
        // `caster` supplies the mesh, the cull mode and the bones. True when something was drawn.
        // A CUT-OUT caster (its material has alphaTest) is drawn with a pixel shader that discards the holes of the material's
        // picture, so its material is bound here too (constant buffer b2 + textures, like the colour pass); the planner keeps
        // casters with different cut-out materials in different draws.
        bool DrawDepth(FrameContext& ctx, const ShadowCaster& caster, uint32_t lod, uint32_t firstInstance, uint32_t instanceCount);

        // What a draw asks of its shader besides what the material and the mesh say (ShaderFeature). 'ambient': there is a second picture for the light
        // from all around (SceneOutput::ambient). One place: what is made ahead (ShadersAhead) must be what is drawn with.
        static uint32_t PassFeatures(const Material& material, bool ambient, bool solidPart, bool ripples, bool waves, bool impostor, bool givesWay);

    private:
        void LoadCamera(FrameContext& ctx, bool steady = false);          // m_View / m_Proj / m_CameraPos from the camera (identity when there is none)
        void UploadFrameConstants();                 // b0, from m_View / m_Proj
        void UploadDrawConstants(uint32_t instanceBase);   // b8
        void UploadBones(RHI::IBuffer& target, const std::vector<DirectX::XMFLOAT4X4>& bones);
        // The bones a draw uses: its pose, or (a mesh that has blend attributes but no pose: no Animator above it,
        // or none published yet) identity matrices. Such a mesh still runs the skinning shader; without this it would read
        // whatever the last character left in b1. A pose that is ALREADY in b1 (the previous skinned draw of this pass had
        // the same bone vector: the submeshes of one character) is not uploaded again.
        void UploadBonesFor(const Mesh& mesh, const std::vector<DirectX::XMFLOAT4X4>* bones);
        void BindMaterial(FrameContext& ctx, Material& material);
        // The GPU terrain: its images and b11 for a draw of its patch (nothing when 'patch' is the one bound already; null binds nothing).
        void BindTerrainPatch(const TerrainPatchDraw* patch);
        // The rings on the water that is drawn (DrawItem::ripples), the same way.
        void BindRipples(const RippleDraw* ripples);
        void BindWaves(const WaveDraw* waves);
        void BindImpostor(const ImpostorDraw* impostor);
        void DrawItemNow(FrameContext& ctx, const DrawItem& item, bool solidPart);
        // 'afterPrepass': the depth pre-pass already drew this surface; 'solidPart': DrawSolidPart (see GetPipeline's flags)
        void DrawMesh(FrameContext& ctx, Mesh& mesh, Material& material, uint32_t submeshIndex, uint32_t lod,
                      bool afterPrepass, bool solidPart, uint32_t firstInstance, uint32_t instanceCount);
        // 'shape': draw these buffers, the mesh's shape alone (Mesh::GetDepthBuffers), in place of its own
        void IssueDraw(FrameContext& ctx, Mesh& mesh, uint32_t submeshIndex, uint32_t lod, uint32_t firstInstance, uint32_t instanceCount,
                       const MeshBuffers* shape = nullptr);
        std::shared_ptr<ShaderProgram> ResolveProgram(FrameContext& ctx, Mesh& mesh, Material& material, bool solidPart = false);
        RHI::IPipeline* DepthPipelineFor(FrameContext& ctx, Mesh& mesh, RHI::CullMode cull, const Material* cutout);
        RHI::IPipeline* PrepassPipelineFor(FrameContext& ctx, Mesh& mesh, Material& material);

        std::shared_ptr<RHI::IBuffer> m_FrameCB;          // b0, per pass
        std::shared_ptr<RHI::IBuffer> m_DrawCB;           // b8, per draw
        std::shared_ptr<RHI::IBuffer> m_BoneCB;
        std::shared_ptr<RHI::IBuffer> m_PreviousBoneCB;   // b12, DrawMotion
        const std::vector<DirectX::XMFLOAT4X4>* m_LastPreviousBones = nullptr;
        std::shared_ptr<RHI::IBuffer> m_PatchCB;          // b11, per GPU terrain draw
        const TerrainPatchDraw* m_BoundPatch = nullptr;   // whose images and constants are bound now (reset by every Begin*)
        std::shared_ptr<RHI::IBuffer> m_RipplesCB;        // b13, per draw of water with rings
        const RippleDraw* m_Ripples = nullptr;            // of the item being drawn: its shader is the one that reads them
        const RippleDraw* m_BoundRipples = nullptr;       // bound now (reset by BeginPass)
        std::shared_ptr<RHI::IBuffer> m_WavesCB;          // b11 too, per draw of water with waves that have a height
        const WaveDraw* m_Waves = nullptr;                // as m_Ripples
        const WaveDraw* m_BoundWaves = nullptr;
        std::shared_ptr<RHI::IBuffer> m_ImpostorCB;       // b11 once more, per draw of things that are pictures of themselves
        const ImpostorDraw* m_Impostor = nullptr;         // as m_Ripples
        const ImpostorDraw* m_BoundImpostor = nullptr;
        bool m_GivesWay = false;                          // DrawItem::givesWay of the item being drawn
        bool m_BonesAreIdentity = false;                  // b1 currently holds identity matrices (skip re-uploading them)
        const std::vector<DirectX::XMFLOAT4X4>* m_LastBones = nullptr;   // b1 currently holds THIS pose (skip re-uploading it)
        uint32_t m_InstanceLimit = 0;                     // valid elements of the instance buffer bound at t37; draws are clipped to it

        // cached "what is bound right now" -> skip redundant GPU calls. Reset in BeginPass().
        RHI::IPipeline* m_LastPipeline = nullptr;
        Material*       m_LastMaterial = nullptr;
        const MeshBuffers* m_LastBuffers = nullptr;

        // per-pass copies of camera data (XMFLOAT4X4, not XMMATRIX: no alignment worries in members)
        DirectX::XMFLOAT4X4 m_View{}, m_Proj{};
        DirectX::XMFLOAT3   m_CameraPos{};
        float               m_Time = 0.0f;
        float               m_ReceiveShadows = 1.0f;     // per draw: DrawItem::receivesShadows
        RHI::ICommandBuffer* m_Cmd = nullptr;

        // what the draws of this pass are counted as: scene draws, shadow caster draws or depth pre-pass draws
        enum class DrawKind { Scene, ShadowCaster, Prepass };
        DrawKind            m_Kind = DrawKind::Scene;

        // depth-only drawing (shadow pass)
        int32_t             m_DepthBias = 0;
        float               m_SlopeBias = 0.0f;
        const Mesh*         m_DepthMesh = nullptr;       // the pipeline below was built for this mesh + cull mode
        RHI::CullMode       m_DepthCull = RHI::CullMode::Back;
        const Material*     m_DepthCutout = nullptr;     // ... and for this cut-out material (null = a solid caster)
        RHI::IPipeline*     m_DepthPipeline = nullptr;   // owned by the ResourceCache
        const MeshBuffers*  m_DepthShape = nullptr;      // what that pipeline reads: the mesh's shape alone, or null = the mesh's own buffers

        // the depth pre-pass pipeline of the last (material, mesh): items arrive sorted by exactly that, so the shader
        // lookup (a string key) happens once per run of equal items, not once per draw
        const Material*     m_PrepassMaterial = nullptr;
        const Mesh*         m_PrepassMesh = nullptr;
        RHI::IPipeline*     m_PrepassPipeline = nullptr; // owned by the ResourceCache
    };
}
