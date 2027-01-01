#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
	using Microsoft::WRL::ComPtr;

	class D3D11Buffer : public IBuffer, public D3D11Object
	{
	public:
		D3D11Buffer(ID3D11Device* device, const BufferDesc& desc);
		~D3D11Buffer()override = default;

		//IGraphicsResource
		const std::string& GetDebugName() const override { return m_DebugName; }
		void SetDebugName(const std::string& name) override;
		uint64_t GetGPUHandle()const override {
			return reinterpret_cast<uint64_t>(m_Buffer.Get());
		}
		size_t GetMemoryUsage() const override { return m_Desc.size; }
		bool IsValid()const override { return m_Buffer || !m_Device; }
		bool ContentsLost() const override { return m_ContentsLost; }

		//D3D11Object
		void Drop() override;
		bool Make(ID3D11Device* device) override;

		//Buffer
		BufferType GetType() const override { return m_Desc.type; }
		uint32_t GetSize()const override { return m_Desc.size; }
		uint32_t GetStride()const override { return m_Desc.stride; }

		bool Update(const void* data, uint32_t size, uint32_t offset) override;
		bool Read(void* outData, uint32_t size, uint32_t offset) override;
		void* Map() override;
		void UnMap() override;
		void* MapRange(uint32_t offset, uint32_t size) override;   // pair with UnMap()


		//D3D11-Specific
		ID3D11Buffer* GetD3D11Buffer()const { return m_Buffer.Get(); }
		// Read-only view for StructuredBuffer<T>. Null unless the buffer is BufferType::Storage.
		ID3D11ShaderResourceView* GetSRV() const { return m_SRV.Get(); }

	private:
		bool Create(ID3D11Device* device, const void* data);
		void Keep(const void* data, uint32_t size, uint32_t offset);
		void Mapped() { m_Kept = {}; m_ContentsLost = false; }      // (what is written there is not seen here)

		ComPtr<ID3D11Buffer> m_Buffer;
		ComPtr<ID3D11ShaderResourceView> m_SRV;
		D3D11_USAGE m_D3DUsage = D3D11_USAGE_DEFAULT;   // what was actually created (can differ from m_Desc.usage)
		uint32_t    m_ByteWidth = 0;                    // real size in bytes (constant buffers are rounded up to 16)
		ComPtr<ID3D11Device> m_Device;
		ComPtr<ID3D11DeviceContext> m_Context;
		BufferDesc  m_Desc;
		std::vector<uint8_t> m_Kept;                    // what the CPU wrote, for Make (see BufferDesc::makerRefills)
		bool        m_HadData = false;
		bool        m_ContentsLost = false;
		std::string m_DebugName;

	};
}

