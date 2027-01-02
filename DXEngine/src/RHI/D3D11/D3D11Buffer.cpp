#include "dxpch.h"
#include "core/Log.h"
#include "D3D11Buffer.h"
#include <cstring>


namespace DXEngine::RHI
{
	static UINT GetBindFlags(const BufferDesc& desc)
	{
		switch (desc.type) {
		case BufferType::Vertex: return D3D11_BIND_VERTEX_BUFFER;
		case BufferType::Index: return D3D11_BIND_INDEX_BUFFER;
		case BufferType::Uniform: return D3D11_BIND_CONSTANT_BUFFER;
		case BufferType::Storage: return D3D11_BIND_SHADER_RESOURCE;
		default: return 0;
		}
	}

	D3D11Buffer::D3D11Buffer(ID3D11Device* device, const BufferDesc& desc)
		:m_Desc(desc)
	{
		// Rules every backend shares (structured-buffer stride, Static needs data, ...): fail with a sentence that
		// says what is wrong instead of a bare HRESULT.
		const std::string problem = ValidateBufferDesc(desc);
		if (!problem.empty())
		{
			Log::Error("RHI", "D3D11Buffer: " + problem);
			throw std::runtime_error("Invalid buffer description: " + problem);
		}

		m_HadData = desc.initialData != nullptr;
		m_Desc.initialData = nullptr;                         // (the caller's, and only good until we return)
		m_DebugName = desc.debugName;
		if (m_HadData && !desc.makerRefills)
		{
			const uint8_t* data = static_cast<const uint8_t*>(desc.initialData);
			m_Kept.assign(data, data + desc.size);
			m_Kept.resize((desc.size + 15) & ~15u);           // (constants are rounded up)
		}
		if (!Create(device, desc.initialData))
		{
			if (!Gone(device)) throw std::runtime_error("Failed to create D3D11 buffer");
			Drop();
			m_ContentsLost = m_Kept.empty();
		}
	}

	// Of constants always: a material writes its own only when they change. Of others that are written again and again, never.
	void D3D11Buffer::Keep(const void* data, uint32_t size, uint32_t offset)
	{
		m_ContentsLost = false;
		if (m_Kept.empty() && m_Desc.type != BufferType::Uniform) return;
		if (m_Kept.size() < m_ByteWidth) m_Kept.resize(m_ByteWidth);
		std::memcpy(m_Kept.data() + offset, data, size);
	}

	void D3D11Buffer::Drop()
	{
		m_SRV.Reset();
		m_Buffer.Reset();
		m_Context.Reset();
		m_Device.Reset();
	}

	bool D3D11Buffer::Make(ID3D11Device* device)
	{
		m_ContentsLost = m_Kept.empty();
		if (m_ContentsLost && m_HadData && m_Desc.makerRefills) return true;      // its maker makes another: this one stays empty
		return Create(device, m_Kept.empty() ? nullptr : m_Kept.data());
	}

	bool D3D11Buffer::Create(ID3D11Device* device, const void* data)
	{
		const BufferDesc& desc = m_Desc;
		m_Device = device;
		m_Context.Reset();
		device->GetImmediateContext(m_Context.GetAddressOf());

		//16 bytes aligned if constant buffer
		uint32_t size = desc.size;
		if (desc.type == BufferType::Uniform)
		{
			size = (size + 15) & ~15;
		}
		m_ByteWidth = size;

		D3D11_BUFFER_DESC bufferDesc = {};
		bufferDesc.ByteWidth = size;
		bufferDesc.Usage = desc.usage == BufferUsage::Static ? D3D11_USAGE_IMMUTABLE : D3D11_USAGE_DYNAMIC;
		bufferDesc.BindFlags = GetBindFlags(desc);
		bufferDesc.CPUAccessFlags = desc.usage == BufferUsage::Static ? 0 : D3D11_CPU_ACCESS_WRITE;

		if (desc.type == BufferType::Storage)
		{
			bufferDesc.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
			bufferDesc.StructureByteStride = desc.stride;
		}

		D3D11_SUBRESOURCE_DATA* pInitData = nullptr;
		D3D11_SUBRESOURCE_DATA initData = {};
		if (data) {
			initData.pSysMem = data;
			pInitData = &initData;
		}

		HRESULT hr = device->CreateBuffer(&bufferDesc, pInitData, m_Buffer.GetAddressOf());
		if (FAILED(hr)) return false;

		// Storage buffers are read in shaders: create the view once, here (a view is cheap, and the command buffer
		// then only has to hand it to the pipeline).
		if (bufferDesc.BindFlags & D3D11_BIND_SHADER_RESOURCE)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
			srvDesc.Format = DXGI_FORMAT_UNKNOWN;                 // structured buffers have no format
			srvDesc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
			srvDesc.Buffer.FirstElement = 0;
			srvDesc.Buffer.NumElements = size / desc.stride;

			hr = device->CreateShaderResourceView(m_Buffer.Get(), &srvDesc, m_SRV.GetAddressOf());
			if (FAILED(hr))
			{
				m_Buffer.Reset();
				return false;
			}
		}

		if (!m_DebugName.empty()) {
			SetDebugName(std::string(m_DebugName));
		}
		return true;
	}
	void D3D11Buffer::SetDebugName(const std::string& name)
	{
		m_DebugName = name;
		if (m_Buffer)
		{
			m_Buffer->SetPrivateData(WKPDID_D3DDebugObjectName, static_cast<UINT>(name.length()), name.c_str());
		}
		if (m_SRV)
		{
			const std::string viewName = name + ".SRV";   // shows up in RenderDoc / PIX next to the buffer
			m_SRV->SetPrivateData(WKPDID_D3DDebugObjectName, static_cast<UINT>(viewName.length()), viewName.c_str());
		}
	}
	bool D3D11Buffer::Update(const void* data, uint32_t size, uint32_t offset)
	{
		if (data && !m_Buffer && m_Desc.type == BufferType::Uniform && offset <= m_ByteWidth && size <= m_ByteWidth - offset)
		{
			Keep(data, size, offset);                     // the device is lost: it is there when there is another
			return true;
		}
		if (!data || !m_Buffer)
		{
			Log::Warning("RHI", "D3D11Buffer: The buffer or data is null");
			return false;
		}

		// A write past the end would be a heap overflow on the Map path (memcpy) and an invalid box otherwise.
		if (offset > m_ByteWidth || size > m_ByteWidth - offset)
		{
			Log::Warning("RHI", "D3D11Buffer::Update: the range is outside the buffer");
			return false;
		}

		if (m_Desc.usage == BufferUsage::Static)
		{
			Log::Warning("RHI", "D3D11Buffer::Update: a Static buffer cannot be updated");
			return false;
		}

		// DISCARD: everything outside [offset, offset + size) is undefined afterwards.
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(m_Context->Map(m_Buffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
		memcpy(static_cast<char*>(mapped.pData) + offset, data, size);
		m_Context->Unmap(m_Buffer.Get(), 0);
		Keep(data, size, offset);
		return true;
	}
}
