#pragma once
#include "../Core/ParticleBatch.h"
#include "../Core/RenderTypes.h"
#include "SceneExtraction.h"

namespace DXEngine
{
    class Scene;

    // ==================================================================
    // ParticleExtraction: Scene -> ParticleBatch (roadmap P3). For every entity with a ParticleEmitterComponent whose emitter has living
    // particles:
    //   1. InstancePacker turns the particles into 48-byte GPU instances (what cannot change a pixel is left out, alpha particles are
    //      sorted far to near, additive ones are not: ParticleRenderPack.h)
    //   2. the effect's box is tested against the camera's frustum: an effect outside the view costs no upload and no draw
    //   3. the instances are appended to ONE shared array and a ParticleDraw says which range is this emitter's
    //   4. the draws are ordered far effect to near effect (alpha blending needs the order, additive does not mind it)
    //
    // Requires ParticleSystem::Update to have run this frame. Like SceneExtraction it keeps scratch memory between calls, so it must
    // not be called from two threads at once.
    // ==================================================================
    class ParticleExtraction
    {
    public:
        // 'out' is cleared first. stats.particleEmitters / particlesDrawn / particlesDropped are added to.
        void Extract(Scene& scene, const ExtractionCamera& camera, ParticleBatch& out, RenderStatistics& stats, const HiddenSet* hidden = nullptr);

        // The direction the camera looks along in the world (a unit vector), from a row-vector view matrix. Pure: tested.
        static Particles::Float3 CameraForward(const DirectX::XMFLOAT4X4& view);

    private:
        Particles::InstancePacker m_Packer;    // scratch: reused every call
    };
}
