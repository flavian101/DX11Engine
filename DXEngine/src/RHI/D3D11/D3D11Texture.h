#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <unordered_map>
#include <vector>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
	using Microsoft::WRL::ComPtr;

    class D3D11Texture : public ITexture, public D3D11Object {
    public:
        D3D11Texture(ID3D11Device* device, const TextureDesc& desc);
        D3D11Texture(ID3D11Device* device,
            ID3D11Texture2D* existingTexture,
            ID3D11RenderTargetView* existingRTV,
            const TextureDesc& desc);
        ~D3D11Texture() override;

        // Every live texture's memory and count, for the device's memory statistics (GPU memory the textures take, estimated).
        static size_t LiveBytes();
        static uint32_t LiveCount();

        // IGraphicsResource
        const std::string& GetDebugName() const override { return m_DebugName; }
        void SetDebugName(const std::string& name) override;
        uint64_t GetGPUHandle() const override {
            return reinterpret_cast<uint64_t>(m_SRV.Get());
        }
        size_t GetMemoryUsage() const override;
        bool IsValid() const override;
        bool ContentsLost() const override { return m_ContentsLost; }

        // D3D11Object
        void Drop() override;
        bool Make(ID3D11Device* device) override;

        // ITexture
        TextureType GetType() const override { return m_Desc.type; }
        TextureFormat GetFormat() const override { return m_Desc.format; }
        uint32_t GetWidth() const override { return m_Desc.firstLevel ? m_Desc.wholeWidth : m_Desc.width; }
        uint32_t GetHeight() const override { return m_Desc.firstLevel ? m_Desc.wholeHeight : m_Desc.height; }
        uint32_t GetDepth() const override { return m_Desc.depth; }
        uint32_t GetMipLevels() const override { return m_Desc.mipLevels + m_Desc.firstLevel; }
        uint32_t GetArraySize() const override { return m_Desc.arraySize; }
        uint32_t GetSampleCount() const override { return m_Desc.sampleCount; }


        bool Update(const void* data, uint32_t mipLevel, uint32_t arraySlice) override;
        bool UpdateRegion(const void* data, uint32_t x, uint32_t y, uint32_t width, uint32_t height) override;
        bool ReadPixels(void* outData, uint32_t mipLevel = 0, uint32_t arraySlice = 0) override;

        bool TakeLevels(ITexture& other) override;
        uint32_t GetFirstLevel() const override { return m_Desc.firstLevel; }

        bool GenerateMips() override;
        void* GetNativeHandle() const override { return m_SRV.Get(); }

        // D3D11-specific
        ID3D11Texture2D* GetD3D11Texture2D() const { return m_Texture2D.Get(); }
        ID3D11Texture3D* GetD3D11Texture3D() const { return m_Texture3D.Get(); }
        ID3D11ShaderResourceView* GetSRV() const { return m_SRV.Get(); }
        ID3D11RenderTargetView* GetRTV() const { return m_RTV.Get(); }
        ID3D11DepthStencilView* GetDSV() const { return m_DSV.Get(); }
        // For a depth buffer that shaders read while things are tested against it; made when first asked for
        ID3D11DepthStencilView* GetReadOnlyDSV();
        // A view to draw into one mip level of one picture (a face of a cube, a slice of an array); made when first asked for, and kept.
        // Null when this texture is no render target, or has no such picture.
        ID3D11RenderTargetView* GetSliceRTV(uint32_t mipLevel, uint32_t arraySlice);

    private:
        size_t m_CountedBytes = 0;                   // what this texture added to LiveBytes
        bool Create(ID3D11Device* device, const void* data);
        // What the CPU writes is kept too, for Make: rows of 'rowBytes', 'rows' of them, to the place of that level and slice. False: not kept.
        bool Keep(const void* data, uint32_t mipLevel, uint32_t arraySlice, size_t x, size_t y, size_t rowBytes, size_t rows);
        bool CreateTexture2D(const TextureDesc& desc);
        bool CreateTexture3D(const TextureDesc& desc);
        bool CreateViews(const TextureDesc& desc, DXGI_FORMAT format);
        uint32_t CalculateMipSize(uint32_t baseDimension, uint32_t mipLevel) const;
        static size_t CalculateCompressedSize(TextureFormat format, uint32_t width, uint32_t height);


        ComPtr<ID3D11Texture2D> m_Texture2D;
        ComPtr<ID3D11Texture3D> m_Texture3D;
        ComPtr<ID3D11ShaderResourceView> m_SRV;
        ComPtr<ID3D11RenderTargetView> m_RTV;
        ComPtr<ID3D11DepthStencilView> m_DSV, m_ReadOnlyDSV;
        std::unordered_map<uint32_t, ComPtr<ID3D11RenderTargetView>> m_SliceRTVs;      // by subresource
        ComPtr<ID3D11Device> m_Device;
        ComPtr<ID3D11DeviceContext> m_Context;

        TextureDesc m_Desc;
        std::vector<uint8_t> m_Kept;                 // what the CPU put into it, for Make (see TextureDesc::makerRefills)
        bool m_HadData = false;
        bool m_ContentsLost = false;
        std::string m_DebugName;
    };

}