#include "dxpch.h"
#include "MeshDrawer.h"
#include "../Cache/ResourceCache.h"
#include "../ShaderCache.h"
#include "camera/Camera.h"
#include "RHI/GraphicsDevice.h"
#include "resources/shader/ShaderProgram.h"
#include "renderer/ConstantBufferTypes.h"     // FrameConstants, DrawConstants, BoneMatrixBuffer, BindSlot
#include "resources/mesh/DepthMesh.h"
#include "resources/mesh/Mesh.h"
#include "resources/material/Material.h"
#include "renderer/Systems/RippleGpu.h"
#include "renderer/Systems/WavesGpu.h"
#include "../Impostors/Impostor.h"

namespace DXEngine
{
    using namespace DirectX;

    // Engine-wide buffers must not share a register with a material texture.
    static_assert(SRV_Lights >= kMaterialRegisterLimit,
                  "SRV_Lights collides with the material texture slots (t0..t31)");
    static_assert(SRV_Lights < SRV_ClusterRanges && SRV_ClusterRanges < SRV_LightIndices, "engine-wide SRV slots are in order");
    static_assert(SRV_LightIndices < SRV_ShadowAtlas && SRV_ShadowAtlas < SRV_ShadowViews, "engine-wide SRV slots are in order");
    static_assert(SRV_ShadowViews < SRV_Instances, "engine-wide SRV slots are in order");

    bool MeshDrawer::Initialize(FrameContext& ctx)
    {
        auto& cache = *ctx.services->resources;
        m_FrameCB = cache.GetOrCreateConstantBuffer("Forward.Frame", sizeof(FrameConstants));
        m_DrawCB  = cache.GetOrCreateConstantBuffer("Forward.Draw",  sizeof(DrawConstants));
        m_BoneCB  = cache.GetOrCreateConstantBuffer("Forward.Bones", sizeof(BoneMatrixBuffer));
        m_PreviousBoneCB = cache.GetOrCreateConstantBuffer("Forward.PreviousBones", sizeof(BoneMatrixBuffer));
        m_PatchCB = cache.GetOrCreateConstantBuffer("Forward.TerrainPatch", sizeof(TerrainPatchConstants));
        m_RipplesCB = cache.GetOrCreateConstantBuffer("Forward.WaterRipples", sizeof(WaterRipplesConstants));
        m_WavesCB = cache.GetOrCreateConstantBuffer("Forward.WaterWaves", sizeof(WaterWavesConstants));
        m_ImpostorCB = cache.GetOrCreateConstantBuffer("Forward.Impostor", sizeof(ImpostorConstants));
        return m_FrameCB && m_DrawCB && m_BoneCB && m_PreviousBoneCB && m_PatchCB && m_RipplesCB && m_WavesCB && m_ImpostorCB;
    }

    void MeshDrawer::LoadCamera(FrameContext& ctx, bool steady)
    {
        if (ctx.camera)
        {
            XMStoreFloat4x4(&m_View, ctx.camera->GetViewMatrix());
            XMStoreFloat4x4(&m_Proj, ctx.camera->GetProjectionMatrix());
            if (!steady && (ctx.jitter.x != 0.0f || ctx.jitter.y != 0.0f)) m_Proj = Temporal::Jittered(m_Proj, ctx.jitter);
            m_CameraPos = ctx.camera->GetPositionFloat3();
        }
        else
        {
            XMStoreFloat4x4(&m_View, XMMatrixIdentity());
            XMStoreFloat4x4(&m_Proj, XMMatrixIdentity());
            m_CameraPos = XMFLOAT3{ 0, 0, 0 };
        }
    }

    void MeshDrawer::BeginPass(FrameContext& ctx)
    {
        m_Cmd          = ctx.cmd;
        m_LastPipeline = nullptr;
        m_LastMaterial = nullptr;
        m_LastBuffers  = nullptr;
        m_BonesAreIdentity = false;                    // another pass may have written b1
        m_LastBones    = nullptr;
        m_BoundPatch   = nullptr;
        m_BoundRipples = nullptr;
        m_BoundWaves   = nullptr;
        m_BoundImpostor = nullptr;
        m_Time         = ctx.worldTime;
        m_Kind         = DrawKind::Scene;
        m_ReceiveShadows = 1.0f;
        m_InstanceLimit = ctx.instanceCount;
        m_PrepassMaterial = nullptr;                   // (what fades draws its depth in here, too: ForwardPass)
        m_PrepassMesh     = nullptr;
        m_PrepassPipeline = nullptr;

        LoadCamera(ctx);
        UploadFrameConstants();                        // once per pass: every draw of it reads the same b0

        // Bindings that stay the same for the whole pass are set ONCE here.
        m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Pixel);   // PS reads View and CameraPosition
        m_Cmd->SetConstantBuffer(m_DrawCB.get(),  CB_Draw,      RHI::ShaderStage::Vertex);  // instance base
        m_Cmd->SetConstantBuffer(m_DrawCB.get(),  CB_Draw,      RHI::ShaderStage::Pixel);   // receive shadows
        m_Cmd->SetConstantBuffer(m_BoneCB.get(),  CB_Bones,     RHI::ShaderStage::Vertex);
        // the world matrices of this view's objects. Null UNBINDS, so a frame without instances reads nothing stale.
        m_Cmd->SetBuffer(ctx.instanceBuffer, SRV_Instances, RHI::ShaderStage::Vertex);

        if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler(ctx.textureBias)) m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Pixel);
        if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler())
            m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Vertex);       // the terrain's displacement reads the layer images (as the depth passes do: never finer)
        if (RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler())
            m_Cmd->SetSampler(clamp, 2, RHI::ShaderStage::Vertex);         // ... and its paint weights

        BindLights(ctx, RHI::ShaderStage::Pixel);
    }

    void MeshDrawer::BindLights(FrameContext& ctx, RHI::ShaderStage stage)
    {
        if (stage != RHI::ShaderStage::Pixel) UploadDrawConstants(0);          // (whether shadows fall on it is said per draw: b9)
        if (ctx.lightBuffer)
            m_Cmd->SetConstantBuffer(ctx.lightBuffer, CB_Scene_Lights, stage);

        // The point + spot lights. Bound unconditionally: a null buffer UNBINDS the slot, so the pixel shader can
        // never read a buffer left over from an earlier frame.
        m_Cmd->SetBuffer(ctx.localLightBuffer, SRV_Lights, stage);

        // Which of those lights reach which part of the screen (the cluster grid).
        if (ctx.clusterBuffer)
            m_Cmd->SetConstantBuffer(ctx.clusterBuffer, CB_Cluster_Data, stage);
        m_Cmd->SetBuffer(ctx.clusterRangeBuffer, SRV_ClusterRanges, stage);
        m_Cmd->SetBuffer(ctx.lightIndexBuffer,   SRV_LightIndices,  stage);

        // The scene's image based lighting (diffuse SH in b8, prefiltered reflections, the sky, the BRDF table). Same rule as the
        // lights: bound unconditionally, a null texture UNBINDS, so a scene without an environment never reads a stale sky.
        if (ctx.ibl.constants)
            m_Cmd->SetConstantBuffer(ctx.ibl.constants, CB_Environment, stage);
        m_Cmd->SetTexture(ctx.ibl.specular, SRV_EnvSpecular, stage);
        m_Cmd->SetTexture(ctx.ibl.brdfLut,  SRV_EnvBrdfLut,  stage);
        m_Cmd->SetTexture(ctx.ibl.sky,      SRV_EnvSky,      stage);
        m_Cmd->SetTexture(ctx.ibl.skyNoise, SRV_SkyNoise,    stage);
        m_Cmd->SetTexture(ctx.ibl.skyBillows, SRV_SkyBillows, stage);
        m_Cmd->SetTexture(ctx.clouds,       SRV_DrawnClouds, stage);
        m_Cmd->SetBuffer(ctx.ibl.probes,      SRV_Probes,     stage);
        m_Cmd->SetTexture(ctx.ibl.probeCubes, SRV_ProbeCubes, stage);
        m_Cmd->SetTexture(ctx.ibl.probeLight, SRV_ProbeLight, stage);
        if (RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler())
            m_Cmd->SetSampler(clamp, 2, stage);

        // Shadows. The atlas and the views are bound unconditionally for the same reason as the lights: null UNBINDS, so
        // a frame without shadows can never read last frame's atlas (and the shadow pass can always bind it as a target).
        m_Cmd->SetTexture(ctx.shadows.atlas,       SRV_ShadowAtlas, stage);
        m_Cmd->SetBuffer(ctx.shadows.viewBuffer,   SRV_ShadowViews, stage);
        if (ctx.shadows.constantBuffer)
            m_Cmd->SetConstantBuffer(ctx.shadows.constantBuffer, CB_Shadow_Data, stage);
        if (RHI::ISampler* shadowSampler = ctx.services->resources->GetShadowSampler())
            m_Cmd->SetSampler(shadowSampler, 1, stage);
    }

    void MeshDrawer::UnbindLights(RHI::ShaderStage stage)
    {
        for (const uint32_t slot : { SRV_Lights, SRV_ClusterRanges, SRV_LightIndices, SRV_ShadowViews, SRV_Probes }) m_Cmd->SetBuffer(nullptr, slot, stage);
        for (const uint32_t slot : { SRV_ShadowAtlas, SRV_EnvSpecular, SRV_EnvBrdfLut, SRV_EnvSky, SRV_SkyNoise, SRV_SkyBillows, SRV_DrawnClouds, SRV_ProbeCubes, SRV_ProbeLight }) m_Cmd->SetTexture(nullptr, slot, stage);
    }

    // ------------------------------------------------------------------
    // Shadow casters
    // ------------------------------------------------------------------
    void MeshDrawer::BeginDepthPass(FrameContext& ctx, int32_t depthBias, float slopeBias)
    {
        m_Cmd          = ctx.cmd;
        m_LastPipeline = nullptr;
        m_LastMaterial = nullptr;
        m_LastBuffers  = nullptr;
        m_BonesAreIdentity = false;                    // another pass may have written b1
        m_LastBones    = nullptr;
        m_BoundPatch   = nullptr;
        m_Kind         = DrawKind::ShadowCaster;
        m_DepthBias    = depthBias;
        m_SlopeBias    = slopeBias;
        m_DepthMesh    = nullptr;
        m_DepthCutout  = nullptr;
        m_DepthShape   = nullptr;
        m_DepthPipeline = nullptr;
        m_Time         = ctx.worldTime;
        m_ReceiveShadows = 0.0f;
        m_CameraPos    = XMFLOAT3{ 0, 0, 0 };
        m_InstanceLimit = ctx.shadows.instanceCount;

        // the caster shader reads b0 (ViewProjection), b8 (instance base), the shadow instance buffer and b1 (bones): nothing else
        XMStoreFloat4x4(&m_View, XMMatrixIdentity());
        XMStoreFloat4x4(&m_Proj, XMMatrixIdentity());
        UploadFrameConstants();                        // SetDepthViewProj replaces it for every view
        m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_DrawCB.get(),  CB_Draw,      RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_BoneCB.get(),  CB_Bones,     RHI::ShaderStage::Vertex);
        m_Cmd->SetBuffer(ctx.shadows.instanceBuffer, SRV_Instances, RHI::ShaderStage::Vertex);

        // a CUT-OUT caster's pixel shader samples the material's picture: the same sampler the colour pass reads it with
        if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler())
        {
            m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Pixel);
            m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Vertex);       // a displaced terrain casts its displaced shape
        }
        if (RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler())
            m_Cmd->SetSampler(clamp, 2, RHI::ShaderStage::Vertex);
    }

    void MeshDrawer::SetDepthViewProj(const XMFLOAT4X4& lightViewProj)
    {
        // The vertex shaders compute clip = (local * World) * ViewProjection (skinned meshes too: World is their Animator's).
        // Putting the light's matrix in View and the identity in Projection makes ViewProjection the light's clip space for all of them.
        m_View = lightViewProj;
        XMStoreFloat4x4(&m_Proj, XMMatrixIdentity());
        UploadFrameConstants();                        // once per VIEW, not per caster
    }

    RHI::IPipeline* MeshDrawer::DepthPipelineFor(FrameContext& ctx, Mesh& mesh, RHI::CullMode cull, const Material* cutout)
    {
        if (&mesh == m_DepthMesh && cull == m_DepthCull && cutout == m_DepthCutout)
            return m_DepthPipeline;                                   // casters are sorted by mesh: this is the usual case

        m_DepthMesh = &mesh;
        m_DepthCull = cull;
        m_DepthCutout = cutout;
        m_DepthPipeline = nullptr;
        m_DepthShape = nullptr;

        const auto& resource = mesh.GetResource();
        if (!resource || !resource->GetVertexData()) return nullptr;

        auto& svc = *ctx.services;
        // the mesh's shape alone when it is ready (Mesh::GetDepthBuffers), the whole mesh until then
        const bool texCoords = cutout && resource->GetVertexData()->GetLayout().HasAttribute(RHI::VertexAttributeType::TexCoord0);
        m_DepthShape = mesh.GetDepthBuffers(texCoords);
        const VertexLayout& layout = m_DepthShape ? DepthMesh::Layout(texCoords) : resource->GetVertexData()->GetLayout();
        std::shared_ptr<ShaderProgram> program = svc.shaders->GetShadowCasterShader(layout, cutout);
        std::shared_ptr<RHI::IPipeline> pipeline = svc.resources->GetDepthOnlyPipeline(layout, resource->GetTopology(), program, cull, m_DepthBias, m_SlopeBias);
        m_DepthPipeline = pipeline.get();                            // the ResourceCache keeps it alive
        return m_DepthPipeline;
    }

    bool MeshDrawer::DrawDepth(FrameContext& ctx, const ShadowCaster& caster, uint32_t lod, uint32_t firstInstance, uint32_t instanceCount)
    {
        if (!caster.mesh || !m_Cmd) return false;
        instanceCount = ClipInstanceCount(firstInstance, instanceCount, m_InstanceLimit);
        if (instanceCount == 0) return false;

        // double-sided materials (cull none) cast from both faces; everything else is drawn the way the camera sees it
        const RHI::CullMode cull = caster.material ? caster.material->GetCullMode() : RHI::CullMode::Back;
        const bool cutout = caster.CutoutMaterial() != nullptr;
        RHI::IPipeline* pipeline = DepthPipelineFor(ctx, *caster.mesh, cull, caster.CutoutMaterial());
        if (!pipeline) return false;

        if (pipeline != m_LastPipeline)
        {
            m_Cmd->SetPipeline(pipeline);
            m_LastPipeline = pipeline;
        }

        // a cut-out is drawn with ITS picture: bind the material when it changes (solid casters read no material)
        if (cutout && caster.material != m_LastMaterial)
        {
            BindMaterial(ctx, *caster.material);
            if (caster.material->GraphMakesHoles()) m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Pixel);      // (a graph reads the time)
            m_LastMaterial = caster.material;
        }

        UploadBonesFor(*caster.mesh, caster.boneMatrices);
        BindTerrainPatch(caster.terrainPatch);
        IssueDraw(ctx, *caster.mesh, caster.submeshIndex, lod, firstInstance, instanceCount, m_DepthShape);
        return true;
    }

    // ------------------------------------------------------------------
    // Depth pre-pass
    // ------------------------------------------------------------------
    void MeshDrawer::BeginPrepass(FrameContext& ctx, bool steady)
    {
        m_Cmd          = ctx.cmd;
        m_LastPipeline = nullptr;
        m_LastMaterial = nullptr;
        m_LastBuffers  = nullptr;
        m_BonesAreIdentity = false;                    // another pass may have written b1
        m_LastBones    = nullptr;
        m_BoundPatch   = nullptr;
        m_Kind         = DrawKind::Prepass;
        m_Time         = ctx.worldTime;
        m_ReceiveShadows = 0.0f;
        m_InstanceLimit = ctx.instanceCount;
        m_PrepassMaterial = nullptr;
        m_PrepassMesh     = nullptr;
        m_PrepassPipeline = nullptr;
        m_LastPreviousBones = nullptr;

        // the colour pass uploads exactly these matrices: the same inputs to the same vertex shader give the same depth
        LoadCamera(ctx, steady);
        UploadFrameConstants();

        m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_DrawCB.get(),  CB_Draw,      RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_BoneCB.get(),  CB_Bones,     RHI::ShaderStage::Vertex);
        m_Cmd->SetBuffer(ctx.instanceBuffer, SRV_Instances, RHI::ShaderStage::Vertex);
        if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler())
            m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Vertex);       // the terrain's displacement (the same depth as the colour pass)
        if (RHI::ISampler* clamp = ctx.services->resources->GetLinearClampSampler())
            m_Cmd->SetSampler(clamp, 2, RHI::ShaderStage::Vertex);
    }

    RHI::IPipeline* MeshDrawer::PrepassPipelineFor(FrameContext& ctx, Mesh& mesh, Material& material)
    {
        if (&material == m_PrepassMaterial && &mesh == m_PrepassMesh)
            return m_PrepassPipeline;

        m_PrepassMaterial = &material;
        m_PrepassMesh     = &mesh;
        m_PrepassPipeline = nullptr;

        std::shared_ptr<ShaderProgram> program = ResolveProgram(ctx, mesh, material);
        if (!program) return nullptr;
        std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetPrepassPipeline(material, mesh, program);
        m_PrepassPipeline = pipeline.get();                           // the ResourceCache keeps it alive
        return m_PrepassPipeline;
    }

    bool MeshDrawer::DrawPrepass(FrameContext& ctx, const DrawItem& item)
    {
        if (!item.mesh || !item.material || !m_Cmd) return false;
        const uint32_t instanceCount = ClipInstanceCount(item.firstInstance, item.instanceCount, m_InstanceLimit);
        if (instanceCount == 0) return false;            // its instances were not uploaded: the colour pass skips it too

        RHI::IPipeline* pipeline = PrepassPipelineFor(ctx, *item.mesh, *item.material);
        if (!pipeline) return false;

        if (pipeline != m_LastPipeline)
        {
            m_Cmd->SetPipeline(pipeline);
            m_LastPipeline = pipeline;
        }

        UploadBonesFor(*item.mesh, item.boneMatrices);
        BindTerrainPatch(item.terrainPatch);
        IssueDraw(ctx, *item.mesh, item.submeshIndex, item.lod, item.firstInstance, instanceCount);
        return true;
    }

    bool MeshDrawer::DrawMotion(FrameContext& ctx, const DrawItem& item)
    {
        if (!item.mesh || !item.material || !m_Cmd || ClipInstanceCount(item.firstInstance, 2, m_InstanceLimit) != 2) return false;
        const auto& resource = item.mesh->GetResource();
        if (!resource || !resource->GetVertexData()) return false;

        const RenderState& state = item.material->GetRenderState();
        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        const std::shared_ptr<ShaderProgram> program = ctx.services->shaders->GetMotionShader(layout, state.alphaTest ? item.material.get() : nullptr);
        const std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetMotionPipeline(*item.mesh, program, state.cull);
        if (!pipeline) return false;
        if (pipeline.get() != m_LastPipeline)
        {
            m_Cmd->SetPipeline(pipeline.get());
            m_LastPipeline = pipeline.get();               // the ResourceCache keeps it alive
        }
        if (state.alphaTest && item.material.get() != m_LastMaterial)      // a cut-out: its picture says where it has holes
        {
            BindMaterial(ctx, *item.material);
            if (item.material->GraphMakesHoles()) m_Cmd->SetConstantBuffer(m_FrameCB.get(), CB_Transform, RHI::ShaderStage::Pixel);
            if (RHI::ISampler* sampler = ctx.services->resources->GetDefaultSampler(ctx.textureBias)) m_Cmd->SetSampler(sampler, 0, RHI::ShaderStage::Pixel);
            m_LastMaterial = item.material.get();
        }
        UploadBonesFor(*item.mesh, item.boneMatrices);
        if (layout.HasAttribute(RHI::VertexAttributeType::BlendWeights))
        {
            static const std::vector<XMFLOAT4X4> kNone;                     // (no pose: identity, as UploadBonesFor)
            const std::vector<XMFLOAT4X4>* before = item.previousBones ? item.previousBones : item.boneMatrices ? item.boneMatrices : &kNone;
            if (before != m_LastPreviousBones) UploadBones(*m_PreviousBoneCB, *before);
            m_LastPreviousBones = before;
            m_Cmd->SetConstantBuffer(m_PreviousBoneCB.get(), CB_PreviousBones, RHI::ShaderStage::Vertex);
        }
        IssueDraw(ctx, *item.mesh, item.submeshIndex, item.lod, item.firstInstance, 1);
        return true;
    }

    bool MeshDrawer::DrawHighlightMask(FrameContext& ctx, const DrawItem& item, const std::shared_ptr<ShaderProgram>& mask, bool depthTested)
    {
        if (!item.mesh || !item.material || !m_Cmd) return false;
        const uint32_t instanceCount = ClipInstanceCount(item.firstInstance, item.instanceCount, m_InstanceLimit);
        if (instanceCount == 0) return false;

        std::shared_ptr<ShaderProgram> program = ResolveProgram(ctx, *item.mesh, *item.material);
        if (!program) return false;
        std::shared_ptr<RHI::IPipeline> pipeline = ctx.services->resources->GetHighlightMaskPipeline(*item.material, *item.mesh, program, mask, depthTested);
        if (!pipeline) return false;
        if (pipeline.get() != m_LastPipeline)
        {
            m_Cmd->SetPipeline(pipeline.get());
            m_LastPipeline = pipeline.get();               // the ResourceCache keeps it alive
        }
        UploadBonesFor(*item.mesh, item.boneMatrices);
        BindTerrainPatch(item.terrainPatch);
        IssueDraw(ctx, *item.mesh, item.submeshIndex, item.lod, item.firstInstance, instanceCount);
        return true;
    }

    // ------------------------------------------------------------------
    void MeshDrawer::Draw(FrameContext& ctx, const DrawItem& item) { DrawItemNow(ctx, item, false); }

    void MeshDrawer::DrawSolidPart(FrameContext& ctx, const DrawItem& item)
    {
        if (item.material && item.material->HasSolidPart()) DrawItemNow(ctx, item, true);
    }

    void MeshDrawer::DrawItemNow(FrameContext& ctx, const DrawItem& item, bool solidPart)
    {
        if (!item.mesh || !item.material || !m_Cmd) return;

        // instances past the uploaded range read nothing valid: draw only the ones that exist (none = skip the draw)
        const uint32_t instanceCount = ClipInstanceCount(item.firstInstance, item.instanceCount, m_InstanceLimit);
        if (instanceCount == 0) return;

        m_ReceiveShadows = item.receivesShadows ? 1.0f : 0.0f;

        UploadBonesFor(*item.mesh, item.boneMatrices);
        BindTerrainPatch(item.terrainPatch);
        BindRipples(item.ripples);
        BindWaves(item.waves);
        BindImpostor(item.impostor);
        m_Ripples = item.ripples;
        m_Waves = item.waves;
        m_Impostor = item.impostor;
        m_GivesWay = item.givesWay;
        DrawMesh(ctx, *item.mesh, *item.material, item.submeshIndex, item.lod, item.depthPrepassed, solidPart, item.firstInstance, instanceCount);
        m_Ripples = nullptr;
        m_Waves = nullptr;
        m_Impostor = nullptr;
        m_GivesWay = false;
    }

    // The shader variant of a material on a mesh: the colour pass and the depth pre-pass must pick the SAME program, so
    // they both come through here.
    //    The lookup is four integers and one hash-map find (ShaderVariantKey; the layout's hash and attribute mask are computed
    //    once, when the layout is finalized), so it allocates nothing; the pre-pass still calls it once per run of equal
    //    (material, mesh) items.
    std::shared_ptr<ShaderProgram> MeshDrawer::ResolveProgram(FrameContext& ctx, Mesh& mesh, Material& material, bool solidPart)
    {
        const auto& resource = mesh.GetResource();
        if (!resource || !resource->GetVertexData()) return nullptr;

        auto& svc = *ctx.services;
        const VertexLayout& layout = resource->GetVertexData()->GetLayout();
        // (null: it is being made and nothing can stand in for it, or not even the fallback compiles. Every pass leaves the draw out then)
        const uint32_t features = PassFeatures(material, ctx.targets.ambient != nullptr, solidPart, m_Ripples, m_Waves, m_Impostor, m_GivesWay);
        return svc.shaders->GetShaderForMaterial(layout, &material, features);
    }

    uint32_t MeshDrawer::PassFeatures(const Material& material, bool ambient, bool solidPart, bool ripples, bool waves, bool impostor, bool givesWay)
    {
        // The opaque pass has a second picture bound while ambient occlusion is on (ForwardPass); no other pass has one. Decided from the
        // material's queue, so that the passes that only want its vertex shader (pre-pass, highlight) get the very same variant.
        uint32_t features = solidPart ? ShaderFeature::SolidPart : 0u;
        if (ambient && material.GetRenderQueue() == RenderQueue::Opaque) features |= ShaderFeature::AmbientTarget;
        if (ripples) features |= ShaderFeature::WaterRipples;
        if (waves) features |= ShaderFeature::WaterWaves;
        if (impostor) features |= ShaderFeature::Impostor;
        if (givesWay) features |= ShaderFeature::GivesWay;
        return features;
    }

    void MeshDrawer::DrawMesh(FrameContext& ctx, Mesh& mesh, Material& material, uint32_t submeshIndex, uint32_t lod,
                              bool afterPrepass, bool solidPart, uint32_t firstInstance, uint32_t instanceCount)
    {
        auto& svc = *ctx.services;

        // 1) shader variant -> pipeline (both cached)
        std::shared_ptr<ShaderProgram> program = ResolveProgram(ctx, mesh, material, solidPart);
        if (!program) return;

        std::shared_ptr<RHI::IPipeline> pipeline = svc.resources->GetPipeline(material, mesh, program, afterPrepass, solidPart);
        if (!pipeline) return;

        if (pipeline.get() != m_LastPipeline)
        {
            m_Cmd->SetPipeline(pipeline.get());
            m_LastPipeline = pipeline.get();
            ++ctx.stats.pipelineChanges;
        }

        // 2) material constants + textures
        if (&material != m_LastMaterial)
        {
            BindMaterial(ctx, material);
            m_LastMaterial = &material;
            ++ctx.stats.materialChanges;
        }

        // 3) geometry
        IssueDraw(ctx, mesh, submeshIndex, lod, firstInstance, instanceCount);
    }

    // ------------------------------------------------------------------
    void MeshDrawer::UploadFrameConstants()
    {
        const XMMATRIX view = XMLoadFloat4x4(&m_View);
        const XMMATRIX proj = XMLoadFloat4x4(&m_Proj);

        // C++ (DirectXMath) is row-vector; HLSL cbuffers default to column-major -> transpose on upload.
        FrameConstants cb;
        cb.View           = XMMatrixTranspose(view);
        cb.Projection     = XMMatrixTranspose(proj);
        cb.ViewProjection = XMMatrixTranspose(view * proj);
        cb.cameraPosition = m_CameraPos;
        cb.time           = m_Time;
        m_FrameCB->Update(&cb, sizeof(cb), 0);
    }

    void MeshDrawer::UploadDrawConstants(uint32_t instanceBase)
    {
        DrawConstants cb;
        cb.instanceBase   = instanceBase;
        cb.receiveShadows = m_ReceiveShadows;
        cb.padding[0] = cb.padding[1] = 0.0f;
        m_DrawCB->Update(&cb, sizeof(cb), 0);
    }

    void MeshDrawer::UploadBonesFor(const Mesh& mesh, const std::vector<XMFLOAT4X4>* bones)
    {
        if (bones && !bones->empty())
        {
            if (bones == m_LastBones) return;                    // b1 already holds this pose (same character, next submesh)
            UploadBones(*m_BoneCB, *bones);
            m_LastBones = bones;
            m_BonesAreIdentity = false;
            return;
        }

        const auto& resource = mesh.GetResource();
        if (!resource || !resource->GetVertexData() ||
            !resource->GetVertexData()->GetLayout().HasAttribute(RHI::VertexAttributeType::BlendWeights))
            return;                                              // a static mesh: its shader never reads b1
        if (m_BonesAreIdentity)
            return;

        BoneMatrixBuffer data;
        XMFLOAT4X4 identity;
        XMStoreFloat4x4(&identity, XMMatrixIdentity());
        for (size_t i = 0; i < 128; ++i) data.boneMatrices[i] = identity;
        m_BoneCB->Update(&data, sizeof(data), 0);
        m_BonesAreIdentity = true;
        m_LastBones = nullptr;
    }

    void MeshDrawer::UploadBones(RHI::IBuffer& target, const std::vector<XMFLOAT4X4>& bones)
    {
        BoneMatrixBuffer data;
        XMFLOAT4X4 identity;
        XMStoreFloat4x4(&identity, XMMatrixIdentity());

        const size_t n = std::min<size_t>(bones.size(), 128);
        for (size_t i = 0; i < n; ++i)   data.boneMatrices[i] = bones[i];   // already GPU-ready (AnimationEvaluator)
        for (size_t i = n; i < 128; ++i) data.boneMatrices[i] = identity;

        target.Update(&data, sizeof(data), 0);
    }

    void MeshDrawer::BindMaterial(FrameContext& ctx, Material& material)
    {
        material.UpdateConstantBuffer(ctx.services->device.get());   // no-op unless the material is dirty

        if (RHI::IBuffer* cb = material.GetConstantBuffer())
        {
            m_Cmd->SetConstantBuffer(cb, CB_Material, RHI::ShaderStage::Vertex);   // VS uses texture scale/offset
            m_Cmd->SetConstantBuffer(cb, CB_Material, RHI::ShaderStage::Pixel);
        }

        // textures vector is indexed by TextureSlot, which says the HLSL register number (the slot table guarantees it:
        // the Texture2D declarations the shaders get are generated from the same table)
        const auto& textures = material.GetTextures();
        for (uint32_t slot = 0; slot < textures.size(); ++slot)
            if (textures[slot])
                m_Cmd->SetTexture(textures[slot].get(), MaterialSlots::Register(slot), RHI::ShaderStage::Pixel);

        if (material.GetShadingModel() == ShadingModel::Water)
        {
            ResourceCache& cache = *ctx.services->resources;
            m_Cmd->SetTexture(cache.GetWaterImage(ResourceCache::WaterImage::WindRipples), SRV_WindRipples, RHI::ShaderStage::Pixel);
            m_Cmd->SetTexture(cache.GetWaterImage(ResourceCache::WaterImage::Detail), SRV_WaterDetail, RHI::ShaderStage::Pixel);
            if (RHI::ISampler* sampler = cache.GetWaterSampler(ctx.textureBias)) m_Cmd->SetSampler(sampler, 3, RHI::ShaderStage::Pixel);
        }
        else if (material.GetShadingModel() == ShadingModel::Waterfall)
        {
            ResourceCache& cache = *ctx.services->resources;
            m_Cmd->SetTexture(cache.GetWaterImage(ResourceCache::WaterImage::Fall), SRV_FallImage, RHI::ShaderStage::Pixel);
            if (RHI::ISampler* sampler = cache.GetWaterSampler(ctx.textureBias)) m_Cmd->SetSampler(sampler, 3, RHI::ShaderStage::Pixel);
        }
    }

    void MeshDrawer::BindTerrainPatch(const TerrainPatchDraw* patch)
    {
        if (!patch || patch == m_BoundPatch || !m_Cmd) return;
        m_PatchCB->Update(&patch->constants, sizeof(patch->constants), 0);
        m_Cmd->SetConstantBuffer(m_PatchCB.get(), CB_TerrainPatch, RHI::ShaderStage::Vertex);
        m_Cmd->SetConstantBuffer(m_PatchCB.get(), CB_TerrainPatch, RHI::ShaderStage::Pixel);
        m_Cmd->SetTexture(patch->heights, SRV_TerrainHeights, RHI::ShaderStage::Vertex);
        m_Cmd->SetTexture(patch->holes, SRV_TerrainHoles, RHI::ShaderStage::Pixel);       // null unbinds: no hole is read
        m_Cmd->SetTexture(patch->splat0, SRV_DisplaceSplat0, RHI::ShaderStage::Vertex);
        m_Cmd->SetTexture(patch->splat1, SRV_DisplaceSplat1, RHI::ShaderStage::Vertex);
        m_Cmd->SetTexture(patch->layers, SRV_DisplaceLayers, RHI::ShaderStage::Vertex);
        m_Cmd->SetTexture(patch->mix, SRV_TerrainMix, RHI::ShaderStage::Vertex);
        m_Cmd->SetTexture(patch->mix, SRV_TerrainMix, RHI::ShaderStage::Pixel);
        m_BoundPatch = patch;
        m_BoundWaves = nullptr;
        m_BoundImpostor = nullptr;
    }

    void MeshDrawer::BindRipples(const RippleDraw* ripples)
    {
        if (!ripples || ripples == m_BoundRipples || !m_Cmd) return;
        m_RipplesCB->Update(&ripples->constants, sizeof(ripples->constants), 0);
        m_Cmd->SetConstantBuffer(m_RipplesCB.get(), CB_WaterRipples, RHI::ShaderStage::Pixel);
        m_Cmd->SetTexture(ripples->slopes.get(), SRV_WaterRipples, RHI::ShaderStage::Pixel);
        m_BoundRipples = ripples;
    }

    void MeshDrawer::BindWaves(const WaveDraw* waves)
    {
        if (!waves || waves == m_BoundWaves || !m_Cmd) return;
        m_WavesCB->Update(&waves->constants, sizeof(waves->constants), 0);
        for (const RHI::ShaderStage stage : { RHI::ShaderStage::Vertex, RHI::ShaderStage::Pixel })
        {
            m_Cmd->SetConstantBuffer(m_WavesCB.get(), CB_WaterWaves, stage);
            m_Cmd->SetTexture(waves->bed, SRV_WaterBed, stage);
        }
        m_BoundWaves = waves;
        m_BoundPatch = nullptr;                        // (the terrain's numbers have the same register)
        m_BoundImpostor = nullptr;
    }

    void MeshDrawer::BindImpostor(const ImpostorDraw* impostor)
    {
        if (!impostor || impostor == m_BoundImpostor || !m_Cmd) return;
        m_ImpostorCB->Update(&impostor->constants, sizeof(impostor->constants), 0);
        for (const RHI::ShaderStage stage : { RHI::ShaderStage::Vertex, RHI::ShaderStage::Pixel })
            m_Cmd->SetConstantBuffer(m_ImpostorCB.get(), CB_Impostor, stage);
        m_Cmd->SetTexture(impostor->colour.get(), SRV_ImpostorColour, RHI::ShaderStage::Pixel);
        m_Cmd->SetTexture(impostor->shape.get(), SRV_ImpostorShape, RHI::ShaderStage::Pixel);
        m_Cmd->SetTexture(impostor->surface.get(), SRV_ImpostorSurface, RHI::ShaderStage::Pixel);
        m_BoundImpostor = impostor;
        m_BoundPatch = nullptr;                        // (that register again)
        m_BoundWaves = nullptr;
    }

    void MeshDrawer::IssueDraw(FrameContext& ctx, Mesh& mesh, uint32_t submeshIndex, uint32_t lod, uint32_t firstInstance, uint32_t instanceCount,
                               const MeshBuffers* shape)
    {
        const MeshBuffers& buffers = shape ? *shape : mesh.GetBuffers();
        if (&buffers != m_LastBuffers)
        {
            if (shape) shape->Bind(m_Cmd);
            else       mesh.Bind(m_Cmd);            // uploads to GPU on first use, binds VB + IB
            m_LastBuffers = &buffers;
        }
        if (!buffers.IsValid()) return;             // upload failed: skip instead of drawing garbage
        if (instanceCount == 0) return;

        // The only per-draw constant upload. SV_InstanceID counts from 0 in every draw, so the shader adds the base
        // itself and startInstance stays 0.
        UploadDrawConstants(firstInstance);

        const MeshResource& res = *mesh.GetResource();

        if (res.HasIndices())
        {
            // the submesh at the level asked for (indices are absolute -> baseVertex 0); a submesh past the last draws the whole level 0
            IndexRange range = res.GetIndexRange(submeshIndex, lod);
            if (range.count == 0 && submeshIndex >= res.GetSubMeshCount()) range = { 0, static_cast<uint32_t>(res.GetBaseIndexCount()) };
            const uint32_t start = range.start, count = range.count;
            m_Cmd->DrawIndexedInstanced(count, instanceCount, start, 0, 0);
            if (m_Kind == DrawKind::Scene) ctx.stats.trianglesRendered += (count / 3) * instanceCount;
        }
        else
        {
            const uint32_t vertices = static_cast<uint32_t>(res.GetVertexData()->GetVertexCount());
            m_Cmd->DrawInstanced(vertices, instanceCount, 0, 0);
            if (m_Kind == DrawKind::Scene) ctx.stats.trianglesRendered += (vertices / 3) * instanceCount;
        }
        // shadow caster and pre-pass draws are their own numbers: they are not scene draw calls, and adding them would
        // hide what the scene itself costs
        switch (m_Kind)
        {
        case DrawKind::ShadowCaster:
            ++ctx.stats.shadowCasterDraws;
            ctx.stats.shadowCasterInstances += instanceCount;
            break;
        case DrawKind::Prepass:
            ++ctx.stats.depthPrepassDraws;
            break;
        default:
            ++ctx.stats.drawCalls;
            ctx.stats.instancesDrawn += instanceCount;
            if (instanceCount > 1) ++ctx.stats.instancedDraws;
            break;
        }
    }
}
