#include "dxpch.h"
#include "ModelThumbnailRenderer.h"
#include "EntityBounds.h"
#include "SceneEditing.h"
#include "assets/model/ModelAsset.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "RHI/GraphicsDevice.h"
#include "resources/material/Material.h"
#include "resources/mesh/Mesh.h"
#include "scene/AnimationSystem.h"
#include "scene/SceneFactory.h"
#include "scene/TransformSystem.h"

namespace DXEngine
{
    namespace
    {
        // How a thumbnail looks. Tune here: the renderer's exposure and tone mapper and its dim ambient light apply as well.
        namespace Look
        {
            constexpr float kBackground[4]   = { 0.0147f, 0.0170f, 0.0245f, 1.0f };   // linear light
            constexpr float kFieldOfView     = 0.70f;       // radians (about 40 degrees)
            constexpr float kPitch           = -0.38f;      // looking down a little (radians)
            constexpr float kYaw             = 0.62f;       // the camera stands to the front right of the model
            constexpr float kFraming         = 1.12f;       // 1 = the model's bounding sphere touches the picture's edges
            constexpr DirectX::XMFLOAT3 kKeyDirection  { -0.45f, -0.60f, 0.65f };   // where the light travels to
            constexpr DirectX::XMFLOAT3 kFillDirection {  0.70f, -0.20f, 0.40f };
            constexpr DirectX::XMFLOAT3 kBackDirection {  0.10f, -0.35f, -0.90f };
            constexpr float kKeyIntensity  = 3.2f;
            constexpr float kFillIntensity = 1.1f;
            constexpr float kBackIntensity = 1.8f;
        }

    }

    ModelThumbnailRenderer::ModelThumbnailRenderer() = default;
    ModelThumbnailRenderer::~ModelThumbnailRenderer() { Release(); }

    void ModelThumbnailRenderer::Release()
    {
        m_View.reset();
        m_Ball.reset();
    }

    void ModelThumbnailRenderer::BuildScene()
    {
        if (m_Built) return;
        SceneFactory::CreateDirectionalLight(m_Scene, "Key",  Look::kKeyDirection,  { 1.00f, 0.96f, 0.90f }, Look::kKeyIntensity);
        SceneFactory::CreateDirectionalLight(m_Scene, "Fill", Look::kFillDirection, { 0.62f, 0.72f, 1.00f }, Look::kFillIntensity);
        SceneFactory::CreateDirectionalLight(m_Scene, "Back", Look::kBackDirection, { 1.00f, 1.00f, 1.00f }, Look::kBackIntensity);
        m_Camera = std::make_shared<Camera>();
        m_Built = true;
    }

    bool ModelThumbnailRenderer::Render(Renderer* renderer, const std::shared_ptr<ModelAsset>& asset, int size, Assets::Pixels8& out)
    {
        if (!asset || size <= 0 || !renderer) return false;
        return Take(*renderer, SceneEditing::InstantiateModel(m_Scene, asset, "Preview", { 0.0f, 0.0f, 0.0f }), size, out);          // at the origin
    }

    bool ModelThumbnailRenderer::Render(Renderer* renderer, const std::shared_ptr<Material>& material, int size, Assets::Pixels8& out)
    {
        if (!material || size <= 0 || !renderer || !renderer->GetDevice()) return false;
        return Take(*renderer, Ball(*renderer, material), size, out);
    }

    RHI::ITexture* ModelThumbnailRenderer::Live(Renderer* renderer, const std::shared_ptr<Material>& material, int size, float turn)
    {
        if (!material || size <= 0 || !renderer || !renderer->GetDevice()) return nullptr;
        Entity ball = Ball(*renderer, material);
        ball.Get<TransformComponent>().rotation = { 0.0f, std::sin(turn * 0.5f), 0.0f, std::cos(turn * 0.5f) };
        return Draw(*renderer, ball, size) ? m_View->GetTexture() : nullptr;
    }

    Entity ModelThumbnailRenderer::Ball(Renderer& renderer, const std::shared_ptr<Material>& material)
    {
        if (!m_Ball) m_Ball = Mesh::CreateSphere(renderer.GetDevice(), 0.5f, 48);
        Entity ball = m_Scene.CreateEntity("Preview");
        MeshRendererComponent& drawn = ball.Add<MeshRendererComponent>();
        drawn.mesh = m_Ball;
        drawn.materials = { material };
        return ball;
    }

    bool ModelThumbnailRenderer::Draw(Renderer& renderer, Entity root, int size)
    {
        using namespace DirectX;
        if (!root.IsValid()) return false;
        struct Clear { Scene& scene; Entity root; ~Clear() { scene.DestroyEntity(root); } } clear{ m_Scene, root };       // the preview scene holds no reference to it then
        BuildScene();
        if (!m_View) m_View = renderer.CreateView("Asset thumbnails");
        if (!m_View) return false;
        m_View->SetAntiAliasing(AntiAliasing::Fxaa);     // one picture each: there is nothing to smooth over time
        m_View->SetFixedExposure(0.0f);                  // and the same whichever scene is open

        AnimationSystem::Update(m_Scene, 0.0f);          // a skinned model gets its bone matrices (the first frame of its first clip)
        TransformSystem::Update(m_Scene);

        XMFLOAT3 lo, hi;
        if (!ComputeSubtreeBox(root, lo, hi)) return false;      // nothing to be seen: lights, effects
        const XMFLOAT3 center{ (lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f };

        // The camera: the bounding sphere (center, radius) fills the picture. Aim first, then back off along the view direction.
        const float radius = std::max(0.5f * std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y) + (hi.z - lo.z) * (hi.z - lo.z)), 1e-4f);
        const float distance = radius / std::sin(Look::kFieldOfView * 0.5f) * Look::kFraming;
        m_Camera->SetProjectionParams(Look::kFieldOfView, 1.0f, std::max(distance - radius * 1.5f, radius * 0.02f), distance + radius * 3.0f);
        m_Camera->SetRotation({ Look::kPitch, Look::kYaw, 0.0f });
        const XMFLOAT3 forward = m_Camera->GetForwardVector();
        m_Camera->SetPosition({ center.x - forward.x * distance, center.y - forward.y * distance, center.z - forward.z * distance });

        m_View->SetSize(size, size);
        m_View->SetClearColor(Look::kBackground[0], Look::kBackground[1], Look::kBackground[2], Look::kBackground[3]);
        renderer.Render(*m_View, &m_Scene, m_Camera);
        return true;
    }

    bool ModelThumbnailRenderer::Take(Renderer& renderer, Entity root, int size, Assets::Pixels8& out)
    {
        const std::shared_ptr<RHI::IGraphicsDevice> device = renderer.GetDevice();
        if (!device || !Draw(renderer, root, size)) return false;
        std::vector<uint8_t> pixels;
        bool ok = false;
        if (RHI::ITexture* texture = m_View->GetTexture())
            ok = device->ReadTexture(texture, 0, 0, pixels) && pixels.size() == size_t(size) * size_t(size) * 4;

        if (!ok) return false;
        for (size_t i = 3; i < pixels.size(); i += 4) pixels[i] = 255;       // what the shaders wrote to alpha is not meant for the UI
        out.width = size;
        out.height = size;
        out.rgba = std::move(pixels);
        return true;
    }
}
