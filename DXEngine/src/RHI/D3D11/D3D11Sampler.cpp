#include "dxpch.h"
#include "D3D11Sampler.h"

namespace DXEngine::RHI
{
    D3D11Sampler::D3D11Sampler(ID3D11Device* device, const SamplerDesc& desc)
        : m_Desc(desc)
        , m_DebugName(desc.debugName)
    {
        if (!device)
        {
            throw std::runtime_error("D3D11Sampler: Device cannot be null");
        }
        if (!Make(device) && !Gone(device))
        {
            throw std::runtime_error("Failed to create D3D11 sampler state");
        }
    }

    bool D3D11Sampler::Make(ID3D11Device* device)
    {
        const SamplerDesc& desc = m_Desc;
        D3D11_SAMPLER_DESC samplerDesc = {};
        samplerDesc.Filter = GetD3DFilter(desc);
        samplerDesc.AddressU = GetD3DAddressMode(desc.addressU);
        samplerDesc.AddressV = GetD3DAddressMode(desc.addressV);
        samplerDesc.AddressW = GetD3DAddressMode(desc.addressW);
        samplerDesc.MipLODBias = desc.mipLODBias;
        samplerDesc.MaxAnisotropy = desc.maxAnisotropy;
        samplerDesc.ComparisonFunc = desc.comparison ? D3D11_COMPARISON_LESS_EQUAL : D3D11_COMPARISON_NEVER;
        samplerDesc.MaxLOD = D3D11_FLOAT32_MAX;              // every level there is

        HRESULT hr = device->CreateSamplerState(&samplerDesc, m_Sampler.GetAddressOf());
        if (FAILED(hr)) return false;

        if (!m_DebugName.empty())
        {
            SetDebugName(std::string(m_DebugName));
        }
        return true;
    }

    void D3D11Sampler::SetDebugName(const std::string& name)
    {
        m_DebugName = name;
        if (m_Sampler)
        {
            m_Sampler->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(name.length()), name.c_str());
        }
    }

    D3D11_FILTER D3D11Sampler::GetD3DFilter(const SamplerDesc& desc)
    {
        // Build filter from min, mag, mip filters
        if (desc.minFilter == FilterMode::Anisotropic ||
            desc.magFilter == FilterMode::Anisotropic)
        {
            return desc.comparison ?
                D3D11_FILTER_COMPARISON_ANISOTROPIC :
                D3D11_FILTER_ANISOTROPIC;
        }

        bool minPoint = (desc.minFilter == FilterMode::Point);
        bool magPoint = (desc.magFilter == FilterMode::Point);
        bool mipPoint = (desc.mipFilter == FilterMode::Point);

        if (desc.comparison)
        {
            if (minPoint && magPoint && mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_MAG_MIP_POINT;
            if (minPoint && magPoint && !mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_MAG_POINT_MIP_LINEAR;
            if (minPoint && !magPoint && mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_POINT_MAG_LINEAR_MIP_POINT;
            if (minPoint && !magPoint && !mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_POINT_MAG_MIP_LINEAR;
            if (!minPoint && magPoint && mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_LINEAR_MAG_MIP_POINT;
            if (!minPoint && magPoint && !mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
            if (!minPoint && !magPoint && mipPoint)
                return D3D11_FILTER_COMPARISON_MIN_MAG_LINEAR_MIP_POINT;
            return D3D11_FILTER_COMPARISON_MIN_MAG_MIP_LINEAR;
        }
        else
        {
            if (minPoint && magPoint && mipPoint)
                return D3D11_FILTER_MIN_MAG_MIP_POINT;
            if (minPoint && magPoint && !mipPoint)
                return D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR;
            if (minPoint && !magPoint && mipPoint)
                return D3D11_FILTER_MIN_POINT_MAG_LINEAR_MIP_POINT;
            if (minPoint && !magPoint && !mipPoint)
                return D3D11_FILTER_MIN_POINT_MAG_MIP_LINEAR;
            if (!minPoint && magPoint && mipPoint)
                return D3D11_FILTER_MIN_LINEAR_MAG_MIP_POINT;
            if (!minPoint && magPoint && !mipPoint)
                return D3D11_FILTER_MIN_LINEAR_MAG_POINT_MIP_LINEAR;
            if (!minPoint && !magPoint && mipPoint)
                return D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
            return D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        }
    }

    D3D11_TEXTURE_ADDRESS_MODE D3D11Sampler::GetD3DAddressMode(AddressMode mode)
    {
        return mode == AddressMode::Clamp ? D3D11_TEXTURE_ADDRESS_CLAMP : D3D11_TEXTURE_ADDRESS_WRAP;
    }
}
