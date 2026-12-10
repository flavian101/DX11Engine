#pragma once
// Draws the instances of ONE emitter in ONE draw call (roadmap P3, lesson 76). All the Direct3D; WHAT is drawn (the 48-byte instances, their order,
// what is left out) is decided in ParticleRenderPack.h, which has no Direct3D and is tested natively.
//
// THE DRAW: DrawInstanced(6, N). No vertex buffer, no index buffer, no input layout: the vertex shader builds each quad's corners from the vertex
// number and reads its particle from a structured buffer by the instance number (shaders/particle_vs.hlsl). The buffer is dynamic: each frame it is
// MAPPED with WRITE_DISCARD (the GPU may still be reading last frame's copy; DISCARD hands the CPU a fresh one) and filled with the instances.
//
// STATE: the draw sets its own blend, depth and raster state and puts back the ones it found, so it can follow any other object. Depth is read
// (reversed-Z: GREATER_EQUAL, like the water) but NOT written: a particle is a glow or a puff, it must not hide what is drawn after it.
#include "ParticleRenderPack.h"
#include "Shader.h"
#include "Texture.h"
#include <d3d11.h>
#include <cstddef>
#include <memory>
#include <string>
#include <vector>

class ParticleRenderer {
public:
    explicit ParticleRenderer(ID3D11Device* device);
    ~ParticleRenderer();
    ParticleRenderer(const ParticleRenderer&) = delete;
    ParticleRenderer& operator=(const ParticleRenderer&) = delete;

    bool IsValid() const { return valid_; }

    // The sprite sheet. Does nothing when the name is the one already loaded. "" = no image: the shader draws a soft round blob.
    // A file that cannot be read is logged once and drawn as "no image" (never a crash, never an invisible effect).
    void SetTexture(const std::string& path);
    bool HasTexture() const { return texture_ != nullptr; }

    // Uploads the instances and draws them. Returns how many were drawn (0 when there was nothing to draw or something failed).
    std::size_t Draw(ID3D11DeviceContext* ctx, const Particles::ParticleRenderSettings& render, const std::vector<Particles::ParticleInstance>& instances);

private:
    bool EnsureCapacity(UINT count);
    void ReleaseBuffer();

    ID3D11Device* device_ = nullptr;
    std::shared_ptr<Shader> shader_;
    ID3D11Buffer* instanceBuffer_ = nullptr;
    ID3D11ShaderResourceView* instanceView_ = nullptr;
    UINT capacity_ = 0;                          // instances the buffer holds
    ID3D11Buffer* constants_ = nullptr;
    ID3D11BlendState* alphaBlend_ = nullptr;
    ID3D11BlendState* additiveBlend_ = nullptr;
    ID3D11DepthStencilState* depthState_ = nullptr;
    ID3D11RasterizerState* rasterState_ = nullptr;
    std::unique_ptr<Texture> texture_;
    std::string texturePath_;
    bool valid_ = false;
};
