#include "ParticleObject.h"
#include "Logger.h"
#include <string>

using namespace DirectX;

ParticleObject::ParticleObject(ID3D11Device* device, const Particles::EmitterSettings& settings)
    : emitter_(settings), renderer_(device)
{
}

bool ParticleObject::GetEditorTransform(XMFLOAT3& position, XMFLOAT3& rotation, XMFLOAT3& scale) const
{
    position = position_;
    rotation = { 0.0f, 0.0f, 0.0f };
    scale = { 1.0f, 1.0f, 1.0f };
    return true;
}

bool ParticleObject::SetEditorTransform(const XMFLOAT3& position, const XMFLOAT3&, const XMFLOAT3&)
{
    position_ = position;
    emitter_.SetOrigin({ position.x, position.y, position.z });   // particles are born where the emitter is; those already alive stay where they are
    return true;
}

bool ParticleObject::GetOrientedBounds(XMFLOAT4X4& world, XMFLOAT3& boundsMin, XMFLOAT3& boundsMax) const
{
    // A fixed box to click on and to outline: the particles move, the handle must not.
    XMStoreFloat4x4(&world, XMMatrixTranslation(position_.x, position_.y, position_.z));
    boundsMin = { -0.6f, 0.0f, -0.6f };
    boundsMax = { 0.6f, 1.8f, 0.6f };
    return true;
}

void ParticleObject::Update(float dt)
{
    emitter_.Update(dt);
}

void ParticleObject::Render(ID3D11DeviceContext* ctx, const RenderView& view) const
{
    if (view.kind != ViewKind::Main || !renderer_.IsValid()) return;   // not in the mirror or the sun's map: a glow does not cast a shadow

    Particles::CameraView camera;
    camera.position = { view.lodOrigin.x, view.lodOrigin.y, view.lodOrigin.z };
    camera.forward = { view.cameraForward.x, view.cameraForward.y, view.cameraForward.z };
    const Particles::PackResult packed = packer_.Pack(emitter_, camera);
    if (packed.count == 0) return;

    // The whole effect outside the view costs nothing more: no upload, no draw.
    const XMFLOAT3 boxMin = { packed.boundsMin.x, packed.boundsMin.y, packed.boundsMin.z };
    const XMFLOAT3 boxMax = { packed.boundsMax.x, packed.boundsMax.y, packed.boundsMax.z };
    if (!view.frustum.IntersectsAABB(boxMin, boxMax)) return;

    const Particles::ParticleRenderSettings& render = emitter_.Settings().render;
    renderer_.SetTexture(render.texture);
    const std::size_t drawn = renderer_.Draw(ctx, render, packer_.Instances());
    if (drawn > 0 && !loggedFirstDraw_) {
        loggedFirstDraw_ = true;
        LOG_INFO("Particles '" + std::string(GetEditorName()) + "': first draw, " + std::to_string(drawn) + " particles in one call, " +
                 (render.blend == Particles::ParticleBlend::Additive ? "additive" : "alpha") + " blend, " +
                 (renderer_.HasTexture() ? "sprite " + render.texture : std::string("built-in soft sprite")));
    }
}
