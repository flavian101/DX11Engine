#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
    using Microsoft::WRL::ComPtr;

    class D3D11Sampler : public ISampler, public D3D11Object
    {
    public:
        D3D11Sampler(ID3D11Device* device, const SamplerDesc& desc);
        ~D3D11Sampler() override = default;

        // IGraphicsResource
        const std::string& GetDebugName() const override { return m_DebugName; }
        void SetDebugName(const std::string& name) override;
        bool IsValid() const override { return m_Sampler != nullptr; }

        // D3D11Object
        void Drop() override { m_Sampler.Reset(); }
        bool Make(ID3D11Device* device) override;

        // D3D11-specific
        ID3D11SamplerState* GetD3D11Sampler() const { return m_Sampler.Get(); }

    private:
        ComPtr<ID3D11SamplerState> m_Sampler;
        SamplerDesc m_Desc;
        std::string m_DebugName;

        D3D11_FILTER GetD3DFilter(const SamplerDesc& desc);
        D3D11_TEXTURE_ADDRESS_MODE GetD3DAddressMode(AddressMode mode);
    };

} 


