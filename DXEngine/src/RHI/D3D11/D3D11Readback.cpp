#include "dxpch.h"
#include "D3D11Readback.h"
#include "D3D11Texture.h"
#include <algorithm>
#include <cstring>

namespace DXEngine::RHI
{
    // bytes per pixel of the uncompressed colour formats a frame grab or a test reads; 0 = not readable this way
    UINT BytesPerPixel(DXGI_FORMAT format)
    {
        switch (format)
        {
        case DXGI_FORMAT_R8_UNORM: return 1;
        case DXGI_FORMAT_R8G8_UNORM: case DXGI_FORMAT_R16_FLOAT: return 2;
        case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R16G16_FLOAT: case DXGI_FORMAT_R32_FLOAT: case DXGI_FORMAT_R11G11B10_FLOAT: return 4;
        case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R32G32_FLOAT: return 8;
        case DXGI_FORMAT_R32G32B32A32_FLOAT: return 16;
        default: return 0;
        }
    }

    void D3D11Readback::Drop()
    {
        for (Copy& copy : m_Copies) copy = {};
        m_Context.Reset();
        m_Device.Reset();
    }

    bool D3D11Readback::Make(ID3D11Device* device)
    {
        m_Device = device;
        device->GetImmediateContext(m_Context.ReleaseAndGetAddressOf());
        return true;
    }

    void D3D11Readback::Request(ITexture* source)
    {
        auto* texture = static_cast<D3D11Texture*>(source);
        ID3D11Texture2D* from = texture ? texture->GetD3D11Texture2D() : nullptr;
        Copy& copy = m_Copies[m_Next];
        if (!from || copy.pending) return;                      // all of them are under way: this picture is not read

        D3D11_TEXTURE2D_DESC wanted, has{};
        from->GetDesc(&wanted);
        if (wanted.SampleDesc.Count > 1) return;
        if (copy.texture) copy.texture->GetDesc(&has);
        if (!copy.texture || has.Width != wanted.Width || has.Height != wanted.Height || has.Format != wanted.Format)
        {
            D3D11_TEXTURE2D_DESC desc = {};
            desc.Width = wanted.Width;
            desc.Height = wanted.Height;
            desc.MipLevels = desc.ArraySize = 1;
            desc.Format = wanted.Format;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_STAGING;
            desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
            copy.texture.Reset();
            if (FAILED(m_Device->CreateTexture2D(&desc, nullptr, copy.texture.GetAddressOf()))) return;
        }
        m_Context->CopySubresourceRegion(copy.texture.Get(), 0, 0, 0, 0, from, 0, nullptr);
        copy.pending = true;
        m_Next = (m_Next + 1) % kCopies;
    }

    bool D3D11Readback::Latest(std::vector<uint8_t>& outPixels)
    {
        bool any = false;
        for (int i = 0; i < kCopies; ++i)                       // from the oldest on
        {
            Copy& copy = m_Copies[(m_Next + i) % kCopies];
            if (!copy.pending) continue;
            D3D11_MAPPED_SUBRESOURCE mapped;
            const HRESULT result = m_Context->Map(copy.texture.Get(), 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped);
            if (result == DXGI_ERROR_WAS_STILL_DRAWING) break;  // nor are the later ones done
            copy.pending = false;
            if (FAILED(result)) continue;
            D3D11_TEXTURE2D_DESC desc;
            copy.texture->GetDesc(&desc);
            const size_t row = static_cast<size_t>(desc.Width) * BytesPerPixel(desc.Format);
            outPixels.resize(row * desc.Height);
            for (UINT y = 0; y < desc.Height && row; ++y)
                std::memcpy(outPixels.data() + y * row, static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, row);
            m_Context->Unmap(copy.texture.Get(), 0);
            any = row > 0;
        }
        return any;
    }
}
