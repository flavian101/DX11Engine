#include "ParticleRenderer.h"
#include "Logger.h"
#include "ShaderSlots.h"
#include <algorithm>
#include <cstring>

using namespace Particles;

namespace {
template <typename T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }
constexpr UINT kFirstCapacity = 256;
}  // namespace

ParticleRenderer::ParticleRenderer(ID3D11Device* device) : device_(device)
{
    if (!device_) return;
    // Both shaders read only system values (SV_VertexID, SV_InstanceID): Shader.cpp sees no real vertex attribute and builds no input layout.
    shader_ = ShaderCache::Get(device_, L"shaders/particle_vs.hlsl", L"shaders/particle_ps.hlsl");
    if (!shader_) { LOG_ERROR("Particle shaders could not be loaded: particles will not be drawn"); return; }

    // ALPHA: premultiplied, the water's convention (the pixel shader returns rgb * a): result = src + dest * (1 - src.a).
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    HRESULT hr = device_->CreateBlendState(&blend, &alphaBlend_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle alpha blend state creation failed"); return; }

    // ADDITIVE: result = src + dest (the shader's rgb * a is already the light to add). The alpha channel of the target is left as it was.
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ZERO;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    hr = device_->CreateBlendState(&blend, &additiveBlend_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle additive blend state creation failed"); return; }

    D3D11_DEPTH_STENCIL_DESC depth{};
    depth.DepthEnable = TRUE;
    depth.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;          // read the depth, never write it
    depth.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;            // reversed-Z (DepthMath.h), like the water
    hr = device_->CreateDepthStencilState(&depth, &depthState_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle depth state creation failed"); return; }

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;                           // a quad that faces the camera: both sides, whatever the winding
    raster.DepthClipEnable = TRUE;
    hr = device_->CreateRasterizerState(&raster, &rasterState_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle rasterizer state creation failed"); return; }

    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(ParticleDrawConstants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    hr = device_->CreateBuffer(&cb, nullptr, &constants_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle constant buffer creation failed"); return; }

    valid_ = true;
}

ParticleRenderer::~ParticleRenderer()
{
    ReleaseBuffer();
    SafeRelease(constants_);
    SafeRelease(alphaBlend_);
    SafeRelease(additiveBlend_);
    SafeRelease(depthState_);
    SafeRelease(rasterState_);
}

void ParticleRenderer::ReleaseBuffer()
{
    SafeRelease(instanceView_);
    SafeRelease(instanceBuffer_);
    capacity_ = 0;
}

void ParticleRenderer::SetTexture(const std::string& path)
{
    if (path == texturePath_) return;
    texturePath_ = path;
    texture_.reset();
    if (path.empty() || !device_) return;
    auto loaded = std::make_unique<Texture>(device_, path);
    if (!loaded->IsValid()) { LOG_WARNING("Particle sprite could not be loaded, drawing the built-in soft round sprite instead: " + path); return; }
    texture_ = std::move(loaded);
}

bool ParticleRenderer::EnsureCapacity(UINT count)
{
    if (instanceBuffer_ && count <= capacity_) return true;
    UINT capacity = std::max(kFirstCapacity, capacity_);
    while (capacity < count) capacity *= 2;                      // doubling: a growing effect makes a few buffers, not one per frame
    ReleaseBuffer();

    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = capacity * static_cast<UINT>(sizeof(ParticleInstance));
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    desc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
    desc.StructureByteStride = static_cast<UINT>(sizeof(ParticleInstance));
    HRESULT hr = device_->CreateBuffer(&desc, nullptr, &instanceBuffer_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle instance buffer creation failed"); ReleaseBuffer(); return false; }

    D3D11_SHADER_RESOURCE_VIEW_DESC view{};
    view.Format = DXGI_FORMAT_UNKNOWN;                           // a structured buffer has no format: its structure is its stride
    view.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
    view.Buffer.FirstElement = 0;
    view.Buffer.NumElements = capacity;
    hr = device_->CreateShaderResourceView(instanceBuffer_, &view, &instanceView_);
    if (FAILED(hr)) { LOG_HR(hr, "Particle instance view creation failed"); ReleaseBuffer(); return false; }
    capacity_ = capacity;
    return true;
}

std::size_t ParticleRenderer::Draw(ID3D11DeviceContext* ctx, const ParticleRenderSettings& render, const std::vector<ParticleInstance>& instances)
{
    if (!valid_ || !ctx || instances.empty()) return 0;
    const UINT count = static_cast<UINT>(std::min<std::size_t>(instances.size(), EmitterSettings::kMaxParticlesMax));
    if (!EnsureCapacity(count)) return 0;

    // 1. The instances: DISCARD gives the CPU a fresh copy of the buffer while the GPU may still read last frame's.
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(ctx->Map(instanceBuffer_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return 0;
    std::memcpy(mapped.pData, instances.data(), static_cast<std::size_t>(count) * sizeof(ParticleInstance));
    ctx->Unmap(instanceBuffer_, 0);

    // 2. The constants of this draw.
    const ParticleDrawConstants constants = InstancePacker::MakeConstants(render, texture_ != nullptr);
    if (FAILED(ctx->Map(constants_, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return 0;
    std::memcpy(mapped.pData, &constants, sizeof(constants));
    ctx->Unmap(constants_, 0);

    // 3. Remember the state we found, set ours, draw, put the old state back.
    ID3D11BlendState* oldBlend = nullptr;
    FLOAT oldFactor[4] = {};
    UINT oldMask = 0xffffffff;
    ctx->OMGetBlendState(&oldBlend, oldFactor, &oldMask);
    ID3D11DepthStencilState* oldDepth = nullptr;
    UINT oldStencilRef = 0;
    ctx->OMGetDepthStencilState(&oldDepth, &oldStencilRef);
    ID3D11RasterizerState* oldRaster = nullptr;
    ctx->RSGetState(&oldRaster);

    const FLOAT noFactor[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->OMSetBlendState(render.blend == ParticleBlend::Additive ? additiveBlend_ : alphaBlend_, noFactor, 0xffffffff);
    ctx->OMSetDepthStencilState(depthState_, 0);
    ctx->RSSetState(rasterState_);

    shader_->Apply(ctx);                                         // no input layout: the shaders read only system values
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetConstantBuffers(Slots::kCbParticle, 1, &constants_);
    ctx->PSSetConstantBuffers(Slots::kCbParticle, 1, &constants_);
    ctx->VSSetShaderResources(Slots::kSrvParticleInstances, 1, &instanceView_);
    ID3D11ShaderResourceView* sprite = texture_ ? texture_->GetShaderResourceView() : nullptr;
    ctx->PSSetShaderResources(Slots::kSrvAlbedo, 1, &sprite);

    ctx->DrawInstanced(6, count, 0, 0);                          // two triangles per particle, every particle in ONE call

    ID3D11ShaderResourceView* none = nullptr;
    ctx->VSSetShaderResources(Slots::kSrvParticleInstances, 1, &none);
    ctx->PSSetShaderResources(Slots::kSrvAlbedo, 1, &none);
    ctx->OMSetBlendState(oldBlend, oldFactor, oldMask);
    ctx->OMSetDepthStencilState(oldDepth, oldStencilRef);
    ctx->RSSetState(oldRaster);
    SafeRelease(oldBlend);                                       // the Get calls above each added a reference
    SafeRelease(oldDepth);
    SafeRelease(oldRaster);
    return count;
}
