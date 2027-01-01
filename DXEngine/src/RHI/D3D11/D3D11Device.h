#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <functional>
#include <memory>
#include <mutex>
#include <vector>
#include "D3D11Texture.h"

namespace DXEngine::RHI
{
	using Microsoft::WRL::ComPtr;

	class D3D11Device : public IGraphicsDevice
	{
	public:
		D3D11Device();
		~D3D11Device() override;

		//IGraphicsDevice
		bool Initialize(void* windowHandle, uint32_t width, uint32_t height) override;
		void Shutdown() override;

		std::shared_ptr<IBuffer> CreateBuffer(const BufferDesc& desc) override;
		std::shared_ptr<ITexture> CreateTexture(const TextureDesc& desc) override;
		std::shared_ptr<IShader> CreateShader(const ShaderDesc& desc) override;			///Fix The memory stat calculation 
		std::shared_ptr<IPipeline> CreatePipeline(const PipelineDesc& desc) override;
		std::shared_ptr<ISampler> CreateSampler(const SamplerDesc& desc) override;

		std::shared_ptr<ICommandBuffer> CreateCommandBuffer() override;
		std::shared_ptr<IRenderPass> CreateRenderPass(const RenderPassDesc& desc) override;
		std::shared_ptr<IFence> CreateFence(const FenceDesc& desc) override;
		std::shared_ptr<IQuery> CreateQuery(const QueryDesc& desc) override;
		std::shared_ptr<ITextureReadback> CreateTextureReadback() override;

		void Submit(ICommandBuffer* cmd) override;
		void Submit(ICommandBuffer** cmds, uint32_t count, IFence* signalFence = nullptr) override;

		void Present() override;
		void WaitIdle() override;

		GraphicsAPI GetAPI()const override { return GraphicsAPI::DirectX11; }
		const DeviceCapability& GetCapabilities()const override { return m_Capabilities; }

		void Resize(uint32_t width, uint32_t height) override;
		ITexture* GetBackBuffer() override { return m_BackBuffer.get(); }
		ITexture* GetDepthBuffer() override { return m_DepthStencil.get(); }
		uint32_t GetBackBufferWidth() const override { return m_Width; }
		uint32_t GetBackBufferHeight() const override { return m_Height; }

		// Internal D3D11 access (for advanced users)
		ID3D11Device* GetD3D11Device() const { return m_Device.Get(); }
		ID3D11DeviceContext* GetD3D11Context() const { return m_Context.Get(); }

		//Device info
		void* GetnativeDevice() const override { return m_Device.Get(); }
		uint32_t GetCurrentBackBufferIndex() const override { return 0; } //D3D11 does not expose this
		MemoryStats GetMemoryStats() const override;
		uint64_t GetTimestampFrequency() const override;

		void SetVSync(bool enabled) override { m_VSync = enabled; }
		bool IsVSync() const override { return m_VSync; }

		bool ReadTexture(ITexture* texture, uint32_t mipLevel, uint32_t arraySlice, std::vector<uint8_t>& outPixels) override;

		bool IsLost() const override { return m_Lost; }
		bool Renew() override;
		void AssumeLost() { m_Lost = true; }         // tries the recovery out on a device that is well

		// For tests: makes the device instead of D3D11CreateDeviceAndSwapChain, e.g. one that can be removed on purpose.
		using Maker = std::function<HRESULT(const DXGI_SWAP_CHAIN_DESC&, IDXGISwapChain**, ID3D11Device**, ID3D11DeviceContext**)>;
		static void SetMaker(Maker maker);

	private:
		// Everything this device makes goes through here, on whatever thread: it is remembered, for Renew.
		template<typename T, typename... Args> std::shared_ptr<T> Made(const Args&... args);
		void CheckLost(HRESULT result);

		bool CreateDeviceAndSwapChain(void* windowHandle, uint32_t width, uint32_t height);
		bool CreateDeviceAndSwapChain(void* windowHandle, uint32_t width, uint32_t height, bool flipModel);
		bool CreateBackBuffer();
		void QueryCapabilities();
	private:
		ComPtr<ID3D11Device> m_Device;
		ComPtr<ID3D11DeviceContext> m_Context;
		ComPtr<IDXGISwapChain> m_SwapChain;
		ComPtr<ID3D11Device> m_Previous;            // the lost one: a loading thread may still have it from GetnativeDevice
		bool m_Lost = false;
		bool m_Hardware = true;                     // it ran on a graphics card (not on Windows' slow stand-in for one)

		std::mutex m_ObjectsMutex;                  // m_Device changes under it too
		std::vector<std::weak_ptr<D3D11Object>> m_Objects;
		size_t m_TidyAt = 256;                      // so many: those that are gone are taken out

		std::shared_ptr<D3D11Texture> m_BackBuffer;
		std::shared_ptr<D3D11Texture> m_DepthStencil;

		DeviceCapability m_Capabilities;
		std::string m_AdapterName;          // the GPU the device runs on (its driver's description)
		uint32_t m_Width = 0;
		uint32_t m_Height = 0;
		HWND m_WindowHandle = nullptr;
		bool m_VSync = false;
		// The swap chain: the flip model (two buffers, no copy through the desktop compositor) where Windows has it, else the old blit
		// model. 'm_Tearing': with V-Sync off a frame is shown as soon as it is done (DXGI_PRESENT_ALLOW_TEARING), not at the next refresh.
		bool m_FlipModel = false;
		bool m_Tearing = false;
		UINT m_SwapChainFlags = 0;                  // presentation interval: see IGraphicsDevice::SetVSync
	};
}

