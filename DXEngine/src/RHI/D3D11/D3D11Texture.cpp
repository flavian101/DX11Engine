#include "dxpch.h"
#include "core/Log.h"
#include "D3D11Texture.h"
#include <atomic>
#include <cstring>


namespace DXEngine::RHI
{
    namespace
    {
        std::atomic<size_t>   g_LiveBytes{ 0 };
        std::atomic<uint32_t> g_LiveCount{ 0 };
    }
    size_t D3D11Texture::LiveBytes() { return g_LiveBytes.load(); }
    uint32_t D3D11Texture::LiveCount() { return g_LiveCount.load(); }
    D3D11Texture::~D3D11Texture()
    {
        g_LiveBytes -= m_CountedBytes;
        if (m_CountedBytes) --g_LiveCount;
    }
	static bool IsDepthFormat(TextureFormat format) {
		return format == TextureFormat::D24_UNORM_S8_UINT ||
			format == TextureFormat::D32_FLOAT ||
			format == TextureFormat::D16_UNORM;
	}

	// The DXGI format of a COLOUR view (and of colour resources). Every TextureFormat is mapped here:
	// the old table silently turned anything it did not know into RGBA8_UNORM.
	static DXGI_FORMAT GetDXGIFormat(TextureFormat format) {
		switch (format) {
		case TextureFormat::RGBA8_UNORM: return DXGI_FORMAT_R8G8B8A8_UNORM;
		case TextureFormat::RGBA8_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
		case TextureFormat::BGRA8_UNORM: return DXGI_FORMAT_B8G8R8A8_UNORM;
		case TextureFormat::RGBA16_FLOAT: return DXGI_FORMAT_R16G16B16A16_FLOAT;
		case TextureFormat::RGBA32_FLOAT: return DXGI_FORMAT_R32G32B32A32_FLOAT;
		case TextureFormat::R8_UNORM: return DXGI_FORMAT_R8_UNORM;
		case TextureFormat::RG8_UNORM: return DXGI_FORMAT_R8G8_UNORM;
		case TextureFormat::R16_FLOAT: return DXGI_FORMAT_R16_FLOAT;
		case TextureFormat::RG16_FLOAT: return DXGI_FORMAT_R16G16_FLOAT;
		case TextureFormat::R32_FLOAT: return DXGI_FORMAT_R32_FLOAT;
		case TextureFormat::RG32_FLOAT: return DXGI_FORMAT_R32G32_FLOAT;
		case TextureFormat::RGB32_FLOAT: return DXGI_FORMAT_R32G32B32_FLOAT;
		case TextureFormat::R11G11B10_FLOAT: return DXGI_FORMAT_R11G11B10_FLOAT;
		case TextureFormat::D24_UNORM_S8_UINT: return DXGI_FORMAT_D24_UNORM_S8_UINT;
		case TextureFormat::D32_FLOAT: return DXGI_FORMAT_D32_FLOAT;
		case TextureFormat::D16_UNORM: return DXGI_FORMAT_D16_UNORM;
		case TextureFormat::BC1_UNORM: return DXGI_FORMAT_BC1_UNORM;
		case TextureFormat::BC3_UNORM: return DXGI_FORMAT_BC3_UNORM;
		case TextureFormat::BC5_UNORM: return DXGI_FORMAT_BC5_UNORM;
		case TextureFormat::BC6H_UFLOAT: return DXGI_FORMAT_BC6H_UF16;
		case TextureFormat::BC7_UNORM: return DXGI_FORMAT_BC7_UNORM;
		case TextureFormat::BC7_SRGB: return DXGI_FORMAT_BC7_UNORM_SRGB;
		default: return DXGI_FORMAT_R8G8B8A8_UNORM;
		}
	}

	// ---- Depth textures need THREE different DXGI formats -------------------------------------------
	// A depth format such as D24_UNORM_S8_UINT cannot carry D3D11_BIND_SHADER_RESOURCE, and
	// CreateTexture2D rejects it ("cannot be bound as a ShaderResource"). The D3D11 recipe:
	//   resource : TYPELESS            (so it can be viewed as depth AND as a readable colour)
	//   DSV      : the real depth format
	//   SRV      : the matching "read the depth / stencil bits" format
	// For non-depth formats all three are the same as GetDXGIFormat().
	static DXGI_FORMAT GetResourceFormat(TextureFormat format) {
		switch (format) {
		case TextureFormat::D24_UNORM_S8_UINT: return DXGI_FORMAT_R24G8_TYPELESS;
		case TextureFormat::D32_FLOAT:         return DXGI_FORMAT_R32_TYPELESS;
		case TextureFormat::D16_UNORM:         return DXGI_FORMAT_R16_TYPELESS;
		default:                               return GetDXGIFormat(format);
		}
	}

	static DXGI_FORMAT GetDSVFormat(TextureFormat format) {
		return GetDXGIFormat(format);   // D24_UNORM_S8_UINT / D32_FLOAT / D16_UNORM
	}

	static DXGI_FORMAT GetSRVFormat(TextureFormat format) {
		switch (format) {
		case TextureFormat::D24_UNORM_S8_UINT: return DXGI_FORMAT_R24_UNORM_X8_TYPELESS;   // depth bits
		case TextureFormat::D32_FLOAT:         return DXGI_FORMAT_R32_FLOAT;
		case TextureFormat::D16_UNORM:         return DXGI_FORMAT_R16_UNORM;
		default:                               return GetDXGIFormat(format);
		}
	}

	static int GetBytesPerPixel(TextureFormat format) { //to be moved in the Interface class since it for all platforms
		switch (format) {
		case TextureFormat::RGBA8_UNORM:        return 4;
		case TextureFormat::RGBA16_FLOAT:       return 8;
		case TextureFormat::RGBA32_FLOAT:       return 16;
		case TextureFormat::R8_UNORM:           return 1;
		case TextureFormat::RG8_UNORM:          return 2;
		case TextureFormat::D24_UNORM_S8_UINT:  return 4;  // 3 bytes depth + 1 byte stencil
		case TextureFormat::D32_FLOAT:          return 4;
		case TextureFormat::D16_UNORM:          return 2;
		case TextureFormat::RGBA8_SRGB:         return 4;
		case TextureFormat::BGRA8_UNORM:        return 4;
		case TextureFormat::R16_FLOAT:          return 2;
		case TextureFormat::RG16_FLOAT:         return 4;
		case TextureFormat::R32_FLOAT:          return 4;
		case TextureFormat::RG32_FLOAT:         return 8;
		case TextureFormat::RGB32_FLOAT:        return 12;
		case TextureFormat::R11G11B10_FLOAT:    return 4;
		case TextureFormat::BC6H_UFLOAT:        return 16; // Compressed: 16 bytes per 4x4 block
		case TextureFormat::BC7_UNORM:          return 16; // Compressed: 16 bytes per 4x4 block
		case TextureFormat::BC7_SRGB:           return 16;
		case TextureFormat::BC1_UNORM:          return 8;  // Compressed: 8 bytes per 4x4 block
		case TextureFormat::BC3_UNORM:          return 16;  // Compressed: 16 bytes per 4x4 block
		case TextureFormat::BC5_UNORM:          return 16;  // Compressed: 16 bytes per 4x4 block
		default:                                return -1; // Unknown format
		}
	}

    static bool IsCompressedFormat(TextureFormat format)
    {
        return format == TextureFormat::BC1_UNORM ||
            format == TextureFormat::BC3_UNORM ||
            format == TextureFormat::BC5_UNORM ||
            format == TextureFormat::BC6H_UFLOAT ||
            format == TextureFormat::BC7_UNORM ||
            format == TextureFormat::BC7_SRGB;
    }

    D3D11Texture::D3D11Texture(ID3D11Device* device, const TextureDesc& desc)
        : m_Desc(desc)
        , m_DebugName(desc.debugName)
    {
        if (!device) {
            throw std::runtime_error("D3D11Texture: Device cannot be null");
        }

        m_HadData = desc.initialData != nullptr;
        m_Desc.initialData = nullptr;                    // (the caller's, and only good until we return)
        if (m_HadData && !desc.makerRefills)
        {
            const uint8_t* data = static_cast<const uint8_t*>(desc.initialData);
            m_Kept.assign(data, data + GetMemoryUsage());          // (the levels lie one after another without gaps: the same sum)
        }
        if (!Create(device, desc.initialData))
        {
            if (!Gone(device)) throw std::runtime_error("D3D11Texture: Failed to create '" + desc.debugName + "'");
            Drop();
            m_ContentsLost = m_Kept.empty();
        }
        m_CountedBytes = (std::max)(GetMemoryUsage(), static_cast<size_t>(1));     // (counted once it exists: a failed one throws before)
        g_LiveBytes += m_CountedBytes;
        ++g_LiveCount;
    }

    void D3D11Texture::Drop()
    {
        m_SliceRTVs.clear();
        m_ReadOnlyDSV.Reset();
        m_DSV.Reset();
        m_RTV.Reset();
        m_SRV.Reset();
        m_Texture2D.Reset();
        m_Texture3D.Reset();
        m_Context.Reset();
        m_Device.Reset();
    }

    bool D3D11Texture::Make(ID3D11Device* device)
    {
        m_ContentsLost = m_Kept.empty();
        if (m_ContentsLost && m_HadData && m_Desc.makerRefills) return true;     // its maker makes another: this one stays empty
        return Create(device, m_Kept.empty() ? nullptr : m_Kept.data());
    }

    bool D3D11Texture::Create(ID3D11Device* device, const void* data)
    {
        m_Device = device;
        m_Context.Reset();
        device->GetImmediateContext(m_Context.GetAddressOf());

        TextureDesc desc = m_Desc;
        desc.initialData = data;
        if (!(desc.type == TextureType::Texture3D ? CreateTexture3D(desc) : CreateTexture2D(desc))) return false;
        if (!CreateViews(desc, GetDXGIFormat(desc.format))) return false;
        if (!m_DebugName.empty()) SetDebugName(std::string(m_DebugName));
        return true;
    }

    D3D11Texture::D3D11Texture(ID3D11Device* device, ID3D11Texture2D* existingTexture, ID3D11RenderTargetView* existingRTV, const TextureDesc& desc)
        :m_Desc(desc),
        m_DebugName(desc.debugName)
    {
        m_Device = device;
        device->GetImmediateContext(m_Context.GetAddressOf());

        m_Texture2D = existingTexture;
        m_RTV = existingRTV;

        // Create an SRV only if the wrapped texture allows it. A swap chain buffer is created with
        // RENDER_TARGET_OUTPUT only, and asking for an SRV on it makes the debug layer report an error.
        D3D11_TEXTURE2D_DESC existingDesc = {};
        m_Texture2D->GetDesc(&existingDesc);
        if (existingDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE) {
            D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
            srvDesc.Format = GetSRVFormat(desc.format);
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            srvDesc.Texture2D.MipLevels = 1;
            srvDesc.Texture2D.MostDetailedMip = 0;

            m_Device->CreateShaderResourceView(m_Texture2D.Get(), &srvDesc, m_SRV.GetAddressOf());
        }

        if (!m_DebugName.empty()) {
            SetDebugName(m_DebugName);
        }

    }

    ID3D11DepthStencilView* D3D11Texture::GetReadOnlyDSV()
    {
        if (!m_ReadOnlyDSV && m_DSV)
        {
            D3D11_DEPTH_STENCIL_VIEW_DESC desc;
            m_DSV->GetDesc(&desc);
            desc.Flags = D3D11_DSV_READ_ONLY_DEPTH | (m_Desc.format == TextureFormat::D24_UNORM_S8_UINT ? D3D11_DSV_READ_ONLY_STENCIL : 0u);
            m_Device->CreateDepthStencilView(m_Texture2D.Get(), &desc, m_ReadOnlyDSV.GetAddressOf());
        }
        return m_ReadOnlyDSV ? m_ReadOnlyDSV.Get() : m_DSV.Get();
    }

    bool D3D11Texture::CreateTexture2D(const TextureDesc& desc) {
        DXGI_FORMAT format = GetResourceFormat(desc.format);   // TYPELESS for depth formats, see above

        D3D11_TEXTURE2D_DESC texDesc = {};
        texDesc.Width = desc.width;
        texDesc.Height = desc.height;
        texDesc.MipLevels = desc.mipLevels;
        texDesc.Format = format;
        texDesc.SampleDesc.Count = 1;
        texDesc.SampleDesc.Quality = 0;
        texDesc.Usage = D3D11_USAGE_DEFAULT;
        texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        // Add bind flags based on usage
        if (desc.isRenderTarget) {
            texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
        }
        if (desc.isDepthStencil) {
            texDesc.BindFlags |= D3D11_BIND_DEPTH_STENCIL;
        }
        // GENERATE_MIPS is for textures the GPU fills with ITexture::GenerateMips(), and D3D11 only
        // accepts it together with RENDER_TARGET. It used to be set whenever mipLevels > 1, so a
        // texture created with a complete mip chain in initialData (or any mipped texture without
        // RENDER_TARGET) failed to create. Follow desc.generateMips instead.
        if (desc.generateMips) {
            texDesc.MiscFlags |= D3D11_RESOURCE_MISC_GENERATE_MIPS;
            texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
        }

        // Handle texture arrays and cubemaps
        if (desc.type == TextureType::TextureCube) {
            texDesc.ArraySize = 6 * desc.arraySize;
            texDesc.MiscFlags |= D3D11_RESOURCE_MISC_TEXTURECUBE;
        }
        else {
            texDesc.ArraySize = desc.arraySize;
        }

        // Handle initial data
        D3D11_SUBRESOURCE_DATA* pInitData = nullptr;
        std::vector<D3D11_SUBRESOURCE_DATA> initDataArray;

        if (desc.initialData) {
            uint32_t numSubresources = texDesc.ArraySize * texDesc.MipLevels;
            initDataArray.resize(numSubresources);

            uint32_t bytesPerPixel = GetBytesPerPixel(desc.format);     // (a compressed format: bytes per 4x4 block)
            const bool compressed = IsCompressedFormat(desc.format);
            const uint8_t* srcData = static_cast<const uint8_t*>(desc.initialData);
            size_t offset = 0;

            for (uint32_t arraySlice = 0; arraySlice < texDesc.ArraySize; ++arraySlice) {
                uint32_t width = desc.width;
                uint32_t height = desc.height;

                for (uint32_t mip = 0; mip < texDesc.MipLevels; ++mip) {
                    uint32_t subresourceIndex = mip + arraySlice * texDesc.MipLevels;

                    // a compressed level is rows of 4x4 blocks: a row is one block high, a 2x2 or 1x1 level is still one block
                    const uint32_t rows  = compressed ? (std::max)(1u, (height + 3) / 4) : height;
                    const uint32_t pitch = compressed ? (std::max)(1u, (width + 3) / 4) * bytesPerPixel : width * bytesPerPixel;
                    initDataArray[subresourceIndex].pSysMem = srcData + offset;
                    initDataArray[subresourceIndex].SysMemPitch = pitch;
                    initDataArray[subresourceIndex].SysMemSlicePitch = 0;

                    offset += static_cast<size_t>(pitch) * rows;

                    // Calculate next mip dimensions
                    width = std::max(1u, width / 2);
                    height = std::max(1u, height / 2);
                }
            }

            pInitData = initDataArray.data();
        }

        HRESULT hr = m_Device->CreateTexture2D(&texDesc, pInitData, m_Texture2D.GetAddressOf());
        return SUCCEEDED(hr);
    }

    bool D3D11Texture::CreateTexture3D(const TextureDesc& desc) {
        DXGI_FORMAT format = GetDXGIFormat(desc.format);

        D3D11_TEXTURE3D_DESC texDesc = {};
        texDesc.Width = desc.width;
        texDesc.Height = desc.height;
        texDesc.Depth = desc.depth;
        texDesc.MipLevels = desc.mipLevels;
        texDesc.Format = format;
        texDesc.Usage = D3D11_USAGE_DEFAULT;
        texDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

        if (desc.isRenderTarget) {
            texDesc.BindFlags |= D3D11_BIND_RENDER_TARGET;
        }

        // Handle initial data
        D3D11_SUBRESOURCE_DATA* pInitData = nullptr;
        std::vector<D3D11_SUBRESOURCE_DATA> initData;         // one per mip: they follow one another, as in a 2D texture's data

        if (desc.initialData) {
            const uint32_t bytesPerPixel = GetBytesPerPixel(desc.format);
            const uint8_t* source = static_cast<const uint8_t*>(desc.initialData);
            uint32_t width = desc.width, height = desc.height, depth = desc.depth;
            for (uint32_t mip = 0; mip < desc.mipLevels; ++mip) {
                initData.push_back({ source, width * bytesPerPixel, width * height * bytesPerPixel });
                source += static_cast<size_t>(width) * height * depth * bytesPerPixel;
                width = std::max(1u, width / 2);
                height = std::max(1u, height / 2);
                depth = std::max(1u, depth / 2);
            }
            pInitData = initData.data();
        }

        HRESULT hr = m_Device->CreateTexture3D(&texDesc, pInitData, m_Texture3D.GetAddressOf());
        return SUCCEEDED(hr);
    }

    bool D3D11Texture::CreateViews(const TextureDesc& desc, DXGI_FORMAT format) {
        HRESULT hr;

        // Create Shader Resource View (SRV)
        D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
        srvDesc.Format = GetSRVFormat(desc.format);   // for depth: the "read the depth bits" format

        if (desc.type == TextureType::Texture3D) {
            srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE3D;
            srvDesc.Texture3D.MipLevels = desc.mipLevels;
            srvDesc.Texture3D.MostDetailedMip = 0;

            hr = m_Device->CreateShaderResourceView(m_Texture3D.Get(), &srvDesc, m_SRV.GetAddressOf());
        }
        else {
            if (desc.type == TextureType::TextureCube) {
                if (desc.arraySize > 1) {
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBEARRAY;
                    srvDesc.TextureCubeArray.NumCubes = desc.arraySize;
                    srvDesc.TextureCubeArray.MipLevels = desc.mipLevels;
                    srvDesc.TextureCubeArray.MostDetailedMip = 0;
                }
                else {
                    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURECUBE;
                    srvDesc.TextureCube.MipLevels = desc.mipLevels;
                    srvDesc.TextureCube.MostDetailedMip = 0;
                }
            }
            else if (desc.type == TextureType::Texture2DArray) {
                srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
                srvDesc.Texture2DArray.ArraySize = desc.arraySize;
                srvDesc.Texture2DArray.MipLevels = desc.mipLevels;
                srvDesc.Texture2DArray.MostDetailedMip = 0;
            }
            else {
                srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
                srvDesc.Texture2D.MipLevels = desc.mipLevels;
                srvDesc.Texture2D.MostDetailedMip = 0;
            }

            hr = m_Device->CreateShaderResourceView(m_Texture2D.Get(), &srvDesc, m_SRV.GetAddressOf());
        }

        if (FAILED(hr)) {
            return false;
        }

        // Create Render Target View (RTV) if needed
        if (desc.isRenderTarget) {
            D3D11_RENDER_TARGET_VIEW_DESC rtvDesc = {};
            rtvDesc.Format = format;

            if (desc.type == TextureType::Texture3D) {
                rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE3D;
                rtvDesc.Texture3D.MipSlice = 0;
                rtvDesc.Texture3D.FirstWSlice = 0;
                rtvDesc.Texture3D.WSize = desc.depth;
                hr = m_Device->CreateRenderTargetView(m_Texture3D.Get(), &rtvDesc, m_RTV.GetAddressOf());
            }
            else {
                const uint32_t slices = desc.type == TextureType::TextureCube ? 6 * desc.arraySize : desc.arraySize;
                if (slices > 1) {
                    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                    rtvDesc.Texture2DArray.MipSlice = 0;
                    rtvDesc.Texture2DArray.ArraySize = slices;
                }
                else {
                    rtvDesc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                    rtvDesc.Texture2D.MipSlice = 0;
                }
                hr = m_Device->CreateRenderTargetView(m_Texture2D.Get(), &rtvDesc, m_RTV.GetAddressOf());
            }

            if (FAILED(hr)) {
                return false;
            }
        }

        // Create Depth Stencil View (DSV) if needed
        if (desc.isDepthStencil && m_Texture2D) {
            D3D11_DEPTH_STENCIL_VIEW_DESC dsvDesc = {};
            dsvDesc.Format = GetDSVFormat(desc.format);

            if (desc.arraySize > 1) {
                dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2DARRAY;
                dsvDesc.Texture2DArray.MipSlice = 0;
                dsvDesc.Texture2DArray.ArraySize = desc.arraySize;
            }
            else {
                dsvDesc.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
                dsvDesc.Texture2D.MipSlice = 0;
            }

            hr = m_Device->CreateDepthStencilView(m_Texture2D.Get(), &dsvDesc, m_DSV.GetAddressOf());
            if (FAILED(hr)) {
                return false;
            }
        }

        return true;
    }

    ID3D11RenderTargetView* D3D11Texture::GetSliceRTV(uint32_t mipLevel, uint32_t arraySlice)
    {
        const uint32_t slices = m_Desc.type == TextureType::TextureCube ? 6 * m_Desc.arraySize : m_Desc.arraySize;
        if (!m_Texture2D || !m_Desc.isRenderTarget || mipLevel >= m_Desc.mipLevels || arraySlice >= slices) return nullptr;
        ComPtr<ID3D11RenderTargetView>& view = m_SliceRTVs[D3D11CalcSubresource(mipLevel, arraySlice, m_Desc.mipLevels)];
        if (!view)
        {
            D3D11_RENDER_TARGET_VIEW_DESC desc = {};
            desc.Format = GetDXGIFormat(m_Desc.format);
            desc.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
            desc.Texture2DArray.MipSlice = mipLevel;
            desc.Texture2DArray.FirstArraySlice = arraySlice;
            desc.Texture2DArray.ArraySize = 1;
            if (FAILED(m_Device->CreateRenderTargetView(m_Texture2D.Get(), &desc, view.GetAddressOf())))
                Log::Warning("RHI", "D3D11Texture: no view to draw into one slice of '" + m_DebugName + "'");
        }
        return view.Get();
    }

    uint32_t D3D11Texture::CalculateMipSize(uint32_t baseDimension, uint32_t mipLevel) const
    {
        // each mip is half the one above, never smaller than one texel
        return mipLevel < 32 ? std::max(1u, baseDimension >> mipLevel) : 1u;
    }

    size_t D3D11Texture::CalculateCompressedSize(TextureFormat format, uint32_t width, uint32_t height)
    {
        uint32_t blocksWide = (width + 3) / 4;
        uint32_t blocksHigh = (height + 3) / 4;
        uint32_t blockCount = blocksWide * blocksHigh;

        size_t bytesPerBlock = 0;
        switch (format) {
        case TextureFormat::BC1_UNORM:
            bytesPerBlock = 8;
            break;
        case TextureFormat::BC3_UNORM:
        case TextureFormat::BC5_UNORM:
        case TextureFormat::BC6H_UFLOAT:
        case TextureFormat::BC7_UNORM:
        case TextureFormat::BC7_SRGB:
            bytesPerBlock = 16;
            break;
        default:
            return 0;
        }

        return blockCount * bytesPerBlock;
    }

    bool D3D11Texture::TakeLevels(ITexture& other)
    {
        auto& from = static_cast<D3D11Texture&>(other);
        if (&from == this || m_Desc.type != TextureType::Texture2D || from.m_Desc.type != TextureType::Texture2D || !m_CountedBytes || !from.m_CountedBytes) return false;
        m_Texture2D.Swap(from.m_Texture2D);
        m_SRV.Swap(from.m_SRV);
        m_RTV.Swap(from.m_RTV);
        m_SliceRTVs.swap(from.m_SliceRTVs);
        std::swap(m_CountedBytes, from.m_CountedBytes);
        std::swap(m_Desc, from.m_Desc);
        m_Kept.swap(from.m_Kept);
        std::swap(m_HadData, from.m_HadData);
        std::swap(m_ContentsLost, from.m_ContentsLost);
        SetDebugName(std::string(m_DebugName));
        return true;
    }

    bool D3D11Texture::Update(const void* data, uint32_t mipLevel, uint32_t arraySlice) {
        if (!data || mipLevel < m_Desc.firstLevel) {
            return false;
        }
        mipLevel -= m_Desc.firstLevel;
        const bool kept = Keep(data, mipLevel, arraySlice, 0, 0, 0, 0);

        if (m_Texture2D) {
            uint32_t subresource = D3D11CalcSubresource(mipLevel, arraySlice, m_Desc.mipLevels);

            uint32_t width = CalculateMipSize(m_Desc.width, mipLevel);
            uint32_t height = CalculateMipSize(m_Desc.height, mipLevel);
            uint32_t rowPitch = width * GetBytesPerPixel(m_Desc.format);

            m_Context->UpdateSubresource(
                m_Texture2D.Get(),
                subresource,
                nullptr,  // Update entire subresource
                data,
                rowPitch,
                0
            );
            return true;
        }

        if (m_Texture3D) {
            uint32_t subresource = mipLevel;

            uint32_t width = CalculateMipSize(m_Desc.width, mipLevel);
            uint32_t height = CalculateMipSize(m_Desc.height, mipLevel);
            uint32_t depth = CalculateMipSize(m_Desc.depth, mipLevel);
            uint32_t rowPitch = width * GetBytesPerPixel(m_Desc.format);
            uint32_t depthPitch = rowPitch * height;

            m_Context->UpdateSubresource(
                m_Texture3D.Get(),
                subresource,
                nullptr,
                data,
                rowPitch,
                depthPitch
            );
            return true;
        }

        return kept;                         // (the device is lost: it is there when there is another)
    }

    bool D3D11Texture::Keep(const void* data, uint32_t mipLevel, uint32_t arraySlice, size_t x, size_t y, size_t rowBytes, size_t rows)
    {
        const bool whole = rows == 0;
        if (m_Desc.makerRefills && m_HadData) { if (whole) m_ContentsLost = false; return false; }
        const uint32_t slices = m_Desc.type == TextureType::TextureCube ? 6 * m_Desc.arraySize : m_Desc.arraySize;
        if (mipLevel >= m_Desc.mipLevels || arraySlice >= slices) return false;
        if (m_Kept.empty()) m_Kept.resize(GetMemoryUsage());        // (one that was made empty, and is filled now)
        m_ContentsLost = false;

        const bool volume = m_Desc.type == TextureType::Texture3D;
        const auto bytes = [&](uint32_t mip)
        {
            const uint32_t width = CalculateMipSize(m_Desc.width, mip), height = CalculateMipSize(m_Desc.height, mip);
            const size_t plane = IsCompressedFormat(m_Desc.format) ? CalculateCompressedSize(m_Desc.format, width, height)
                                                                   : static_cast<size_t>(width) * height * GetBytesPerPixel(m_Desc.format);
            return plane * (volume ? CalculateMipSize(m_Desc.depth, mip) : 1u);
        };
        size_t slice = 0, at = 0;
        for (uint32_t mip = 0; mip < m_Desc.mipLevels; ++mip)
        {
            if (mip == mipLevel) at = slice;
            slice += bytes(mip);
        }
        uint8_t* to = m_Kept.data() + arraySlice * slice + at;
        if (whole) { std::memcpy(to, data, bytes(mipLevel)); return true; }
        const size_t pitch = static_cast<size_t>(CalculateMipSize(m_Desc.width, mipLevel)) * GetBytesPerPixel(m_Desc.format);
        for (size_t row = 0; row < rows; ++row)
            std::memcpy(to + (y + row) * pitch + x, static_cast<const uint8_t*>(data) + row * rowBytes, rowBytes);
        return true;
    }

    bool D3D11Texture::UpdateRegion(const void* data, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        if (!data || m_Desc.firstLevel || m_Desc.type == TextureType::Texture3D || IsCompressedFormat(m_Desc.format) || width == 0 || height == 0 || x + width > m_Desc.width || y + height > m_Desc.height)
            return false;
        const uint32_t pixel = GetBytesPerPixel(m_Desc.format);
        const bool kept = Keep(data, 0, 0, static_cast<size_t>(x) * pixel, y, static_cast<size_t>(width) * pixel, height);
        if (!m_Texture2D) return kept;
        const D3D11_BOX box{ x, y, 0, x + width, y + height, 1 };
        m_Context->UpdateSubresource(m_Texture2D.Get(), 0, &box, data, width * GetBytesPerPixel(m_Desc.format), 0);
        return true;
    }

    bool D3D11Texture::ReadPixels(void* outData, uint32_t mipLevel, uint32_t arraySlice)
    {
        if (!outData || !m_Texture2D)
        {
            Log::Warning("RHI", "D3D11Texture: Cannot Read pixles as either outData or m_Texture2D in null");
            return false;
        }
        if (mipLevel < m_Desc.firstLevel) return false;
        mipLevel -= m_Desc.firstLevel;

        // Create staging texture
        D3D11_TEXTURE2D_DESC texDesc;
        m_Texture2D->GetDesc(&texDesc);

        texDesc.Usage = D3D11_USAGE_STAGING;
        texDesc.BindFlags = 0;
        texDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        texDesc.MiscFlags = 0;

        ComPtr<ID3D11Texture2D> stagingTexture;
        HRESULT hr = m_Device->CreateTexture2D(&texDesc, nullptr, stagingTexture.GetAddressOf());
        if (FAILED(hr))
            return false;

        // Copy texture to staging
        uint32_t subresource = D3D11CalcSubresource(mipLevel, arraySlice, m_Desc.mipLevels);
        m_Context->CopySubresourceRegion(
            stagingTexture.Get(), subresource,
            0, 0, 0,
            m_Texture2D.Get(), subresource,
            nullptr
        );

        // Map and read
        D3D11_MAPPED_SUBRESOURCE mapped;
        hr = m_Context->Map(stagingTexture.Get(), subresource, D3D11_MAP_READ, 0, &mapped);
        if (FAILED(hr))
            return false;

        // Calculate size and copy
        uint32_t width = CalculateMipSize(m_Desc.width, mipLevel);
        uint32_t height = CalculateMipSize(m_Desc.height, mipLevel);

        if (IsCompressedFormat(m_Desc.format)) {
            size_t size = CalculateCompressedSize(m_Desc.format, width, height);
            memcpy(outData, mapped.pData, size);
        }
        else {
            uint32_t bytesPerPixel = GetBytesPerPixel(m_Desc.format);
            uint32_t rowSize = width * bytesPerPixel;

            for (uint32_t row = 0; row < height; ++row) {
                memcpy(
                    static_cast<uint8_t*>(outData) + row * rowSize,
                    static_cast<const uint8_t*>(mapped.pData) + row * mapped.RowPitch,
                    rowSize
                );
            }
        }

        m_Context->Unmap(stagingTexture.Get(), subresource);
        return true;

        return false;
    }

    bool D3D11Texture::GenerateMips() {
        if (!m_SRV) {
            return false;
        }

        if (m_Desc.mipLevels <= 1) {
            return false;  // No mips to generate
        }

        m_Context->GenerateMips(m_SRV.Get());
        return true;
    }

    bool D3D11Texture::IsValid() const {
        bool hasTexture = (m_Texture2D != nullptr) || (m_Texture3D != nullptr);
        bool hasSRV = (m_SRV != nullptr);
        return (hasTexture && hasSRV) || !m_Device;
    }

    size_t D3D11Texture::GetMemoryUsage() const {
        size_t totalSize = 0;

        if (m_Desc.type == TextureType::Texture3D) {
            uint32_t width = m_Desc.width;
            uint32_t height = m_Desc.height;
            uint32_t depth = m_Desc.depth;

            for (uint32_t mip = 0; mip < m_Desc.mipLevels; ++mip) {
                if (IsCompressedFormat(m_Desc.format)) {
                    totalSize += CalculateCompressedSize(m_Desc.format, width, height) * depth;
                }
                else {
                    totalSize += width * height * depth * GetBytesPerPixel(m_Desc.format);
                }
                width = std::max(1u, width / 2);
                height = std::max(1u, height / 2);
                depth = std::max(1u, depth / 2);
            }
        }
        else {
            uint32_t width = m_Desc.width;
            uint32_t height = m_Desc.height;

            for (uint32_t mip = 0; mip < m_Desc.mipLevels; ++mip) {
                if (IsCompressedFormat(m_Desc.format)) {
                    totalSize += CalculateCompressedSize(m_Desc.format, width, height);
                }
                else {
                    totalSize += width * height * GetBytesPerPixel(m_Desc.format);
                }
                width = std::max(1u, width / 2);
                height = std::max(1u, height / 2);
            }

            if (m_Desc.type == TextureType::TextureCube) {
                totalSize *= 6 * m_Desc.arraySize;
            }
            else {
                totalSize *= m_Desc.arraySize;
            }
        }

        return totalSize;
    }

    void D3D11Texture::SetDebugName(const std::string& name) {
        m_DebugName = name;

        if (m_Texture2D) {
            m_Texture2D->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(name.length()), name.c_str());
        }
        if (m_Texture3D) {
            m_Texture3D->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(name.length()), name.c_str());
        }
        if (m_SRV) {
            std::string srvName = name + "_SRV";
            m_SRV->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(srvName.length()), srvName.c_str());
        }
        if (m_RTV) {
            std::string rtvName = name + "_RTV";
            m_RTV->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(rtvName.length()), rtvName.c_str());
        }
        if (m_DSV) {
            std::string dsvName = name + "_DSV";
            m_DSV->SetPrivateData(WKPDID_D3DDebugObjectName,
                static_cast<UINT>(dsvName.length()), dsvName.c_str());
        }
    }
}