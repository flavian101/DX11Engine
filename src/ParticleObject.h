#pragma once
// A particle emitter in the scene (roadmap P3): an Emitter (the simulation, ParticleSim.h) plus the means to draw it (ParticleRenderer.h).
//
// WHAT IS DONE HERE AND WHAT IS NOT YET: it is simulated every Update and drawn in the PARTICLES phase of the frame (after the water, depth read-only),
// it can be added from the editor's Add menu, moved with the gizmo, selected, deleted and undone. It is NOT saved with the scene, it cannot be
// duplicated and the Inspector does not show its settings: that is the component of roadmap P4 (the scene file, the inspector, undo of edits).
#include "ParticleRenderer.h"
#include "ParticleRenderPack.h"
#include "SceneObject.h"
#include <DirectXMath.h>

class ParticleObject final : public SceneObject {
public:
    ParticleObject(ID3D11Device* device, const Particles::EmitterSettings& settings);

    RenderCategory GetRenderCategory() const override { return RenderCategory::Particles; }
    DirectX::XMFLOAT3 GetSortPosition() const override { return position_; }
    const char* GetEditorName() const override { return GetName().empty() ? "Particle emitter" : GetName().c_str(); }
    const char* GetTypeName() const override { return "ParticleEmitter"; }
    bool IsUserContent() const override { return true; }   // the editor may delete it (undo keeps the object itself, so it comes back exactly)
    bool SupportsRotation() const override { return false; }   // (P4: the shape's axis follows the object's rotation)
    bool SupportsScale() const override { return false; }

    bool GetEditorTransform(DirectX::XMFLOAT3& position, DirectX::XMFLOAT3& rotation, DirectX::XMFLOAT3& scale) const override;
    bool SetEditorTransform(const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT3& rotation, const DirectX::XMFLOAT3& scale) override;
    bool GetOrientedBounds(DirectX::XMFLOAT4X4& world, DirectX::XMFLOAT3& boundsMin, DirectX::XMFLOAT3& boundsMax) const override;

    void Update(float dt) override;
    void Render(ID3D11DeviceContext* ctx, const RenderView& view) const override;

    const Particles::Emitter& GetEmitter() const { return emitter_; }

private:
    DirectX::XMFLOAT3 position_{ 0.0f, 0.0f, 0.0f };
    Particles::Emitter emitter_;
    // Render is const (the renderer READS the world) but packing and uploading reuse buffers: they are scratch space, not the object's state.
    mutable Particles::InstancePacker packer_;
    mutable ParticleRenderer renderer_;
    mutable bool loggedFirstDraw_ = false;
};
