#include "dxpch.h"
#include "core/Log.h"
#include "D3D11Device.h"
#include <cstdio>
#include <type_traits>
#include <dxgi1_4.h>
#include "D3D11Query.h"
#include "D3D11Readback.h"
#include "D3D11Pipeline.h"
#include "D3D11Shader.h"
#include "D3D11Buffer.h"
#include "D3D11Texture.h"
#include "D3D11CommandBuffer.h"
#include "D3D11Sampler.h"
#include <dxgi1_6.h>

namespace DXEngine::RHI
{

	D3D11Device::D3D11Device() = default;

	D3D11Device::~D3D11Device()
	{
		Shutdown();
	}

	bool D3D11Device::Initialize(void* windowHandle, uint32_t width, uint32_t height)
	{
		m_WindowHandle = static_cast<HWND>(windowHandle);
		m_Width = width;
		m_Height = height;
		if (!CreateDeviceAndSwapChain(windowHandle, width, height))
		{
			return false;
		}

		if (!CreateBackBuffer()) {
			return false;
		}

		QueryCapabilities();
		return true;
	}

	void D3D11Device::Shutdown()
	{
		m_BackBuffer.reset();
		m_DepthStencil.reset();
		m_SwapChain.Reset();
		m_Context.Reset();
		m_Previous.Reset();
		const std::lock_guard lock(m_ObjectsMutex);
		m_Objects.clear();
		m_Device.Reset();
	}

	template<typename T, typename... Args> std::shared_ptr<T> D3D11Device::Made(const Args&... args)
	{
		ComPtr<ID3D11Device> device;
		{
			const std::lock_guard lock(m_ObjectsMutex);
			device = m_Device;
		}
		// Without the lock: a shader may compile for seconds.
		std::shared_ptr<T> object;
		if constexpr (std::is_constructible_v<T, ID3D11Device*, const Args&...>) object = std::make_shared<T>(device.Get(), args...);
		else
		{
			ComPtr<ID3D11DeviceContext> context;
			if (device) device->GetImmediateContext(context.GetAddressOf());
			object = std::make_shared<T>(device.Get(), context.Get(), args...);
		}

		const std::lock_guard lock(m_ObjectsMutex);
		if (m_Device != device)                              // renewed meanwhile, and this one was not known yet
		{
			object->Drop();
			if (m_Device) object->Make(m_Device.Get());
		}
		if (m_Objects.size() >= m_TidyAt)
		{
			std::erase_if(m_Objects, [](const std::weak_ptr<D3D11Object>& o) { return o.expired(); });
			m_TidyAt = (std::max)(static_cast<size_t>(256), m_Objects.size() * 2);
		}
		m_Objects.push_back(object);
		return object;
	}

	void D3D11Device::CheckLost(HRESULT result)
	{
		if (m_Lost || (result != DXGI_ERROR_DEVICE_REMOVED && result != DXGI_ERROR_DEVICE_RESET && result != DXGI_ERROR_DEVICE_HUNG &&
			result != DXGI_ERROR_DRIVER_INTERNAL_ERROR)) return;
		m_Lost = true;
		const HRESULT why = m_Device->GetDeviceRemovedReason();
		char code[16];
		std::snprintf(code, sizeof code, "%08lX", static_cast<unsigned long>(why));
		Log::Warning("RHI", std::string("the graphics card was lost: ") +
			(why == DXGI_ERROR_DEVICE_HUNG ? "it took too long over something and Windows started it again" :
			 why == DXGI_ERROR_DEVICE_RESET ? "Windows started it again because something it was told to do failed" :
			 why == DXGI_ERROR_DRIVER_INTERNAL_ERROR ? "its driver failed" :
			 why == DXGI_ERROR_DEVICE_REMOVED ? "its driver was updated or stopped, or it was unplugged" : "the reason is not known") + " (" + code + ")");
	}

	bool D3D11Device::Renew()
	{
		if (!m_Device) return false;
		m_Lost = true;
		const std::lock_guard lock(m_ObjectsMutex);

		// Everything of the old one goes first: a window can have only one swap chain of the flip model, and it is there until the last
		// view of its buffers is. (m_Device stays the lost one until there is another: what is made with it is empty, and remade then.)
		std::vector<std::shared_ptr<D3D11Object>> objects;
		objects.reserve(m_Objects.size());
		for (const std::weak_ptr<D3D11Object>& o : m_Objects)
			if (std::shared_ptr<D3D11Object> object = o.lock()) objects.push_back(std::move(object));
		m_Objects.assign(objects.begin(), objects.end());
		if (m_Context)                                              // (while what it draws with still exists)
		{
			m_Context->ClearState();
			m_Context->Flush();
		}
		for (const std::shared_ptr<D3D11Object>& object : objects) object->Drop();
		m_BackBuffer.reset();
		m_DepthStencil.reset();
		m_SwapChain.Reset();
		if (m_Context)
		{
			m_Context->Flush();                                     // (what was let go of goes with this)
			m_Context.Reset();
		}

		ComPtr<ID3D11Device> old = m_Device;
		if (!CreateDeviceAndSwapChain(m_WindowHandle, m_Width, m_Height, m_FlipModel) || !CreateBackBuffer())
		{
			m_BackBuffer.reset();
			m_DepthStencil.reset();
			m_SwapChain.Reset();
			m_Context.Reset();
			m_Device = old;
			return false;
		}
		m_Previous = old;
		QueryCapabilities();

		size_t failed = 0;
		for (const std::shared_ptr<D3D11Object>& object : objects)
			if (!object->Make(m_Device.Get())) ++failed;
		if (D3D11Object::Gone(m_Device.Get())) return false;         // lost again meanwhile
		m_Lost = false;
		if (failed) Log::Error("RHI", std::to_string(failed) + " of " + std::to_string(objects.size()) + " things could not be made again on the new graphics device");
		return true;
	}

	std::shared_ptr<IBuffer> D3D11Device::CreateBuffer(const BufferDesc& desc) {
		return Made<D3D11Buffer>(desc);
	}

	std::shared_ptr<ITexture> D3D11Device::CreateTexture(const TextureDesc& desc) {
		return Made<D3D11Texture>(desc);
	}

	std::shared_ptr<IShader> D3D11Device::CreateShader(const ShaderDesc& desc) {
		return Made<D3D11Shader>(desc);
	}

	std::shared_ptr<IPipeline> D3D11Device::CreatePipeline(const PipelineDesc& desc) {
		return Made<D3D11Pipeline>(desc);
	}

	std::shared_ptr<ISampler> D3D11Device::CreateSampler(const SamplerDesc& desc)
	{
		try
		{
			return Made<D3D11Sampler>(desc);
		}
		catch (const std::exception& e)
		{
			Log::Error("RHI", "Failed to create sampler: " + std::string(e.what()));
			return nullptr;
		}
	}

	std::shared_ptr<ICommandBuffer> D3D11Device::CreateCommandBuffer() {
		return Made<D3D11CommandBuffer>();
	}

	std::shared_ptr<IRenderPass> D3D11Device::CreateRenderPass(const RenderPassDesc& desc)
	{
		//D3D11 does not have explicit render passes, so we return an empty implementation
		Log::Trace("RHI", "D3D11Device::CreateRenderPass - Render passes are implicit in D3D11");
		return nullptr;
	}

	bool D3D11Device::ReadTexture(ITexture* texture, uint32_t mipLevel, uint32_t arraySlice, std::vector<uint8_t>& outPixels)
	{
		outPixels.clear();
		auto* d3dTexture = static_cast<D3D11Texture*>(texture);
		ID3D11Texture2D* source = d3dTexture ? d3dTexture->GetD3D11Texture2D() : nullptr;
		if (!source || mipLevel < d3dTexture->GetFirstLevel())
			return false;                                      // null, or not a 2D texture, or that level is not there now
		mipLevel -= d3dTexture->GetFirstLevel();

		D3D11_TEXTURE2D_DESC desc;
		source->GetDesc(&desc);
		const UINT bytesPerPixel = BytesPerPixel(desc.Format);
		if (bytesPerPixel == 0 || desc.SampleDesc.Count > 1 || mipLevel >= desc.MipLevels || arraySlice >= desc.ArraySize)
			return false;

		const UINT width  = std::max(1u, desc.Width  >> mipLevel);
		const UINT height = std::max(1u, desc.Height >> mipLevel);

		D3D11_TEXTURE2D_DESC stagingDesc = {};
		stagingDesc.Width = width;
		stagingDesc.Height = height;
		stagingDesc.MipLevels = 1;
		stagingDesc.ArraySize = 1;
		stagingDesc.Format = desc.Format;
		stagingDesc.SampleDesc.Count = 1;
		stagingDesc.Usage = D3D11_USAGE_STAGING;
		stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;

		ComPtr<ID3D11Texture2D> staging;
		if (FAILED(m_Device->CreateTexture2D(&stagingDesc, nullptr, staging.GetAddressOf())))
			return false;

		m_Context->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, source,
			D3D11CalcSubresource(mipLevel, arraySlice, desc.MipLevels), nullptr);

		D3D11_MAPPED_SUBRESOURCE mapped;
		if (FAILED(m_Context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &mapped)))     // waits for the copy
			return false;

		const size_t rowBytes = static_cast<size_t>(width) * bytesPerPixel;
		outPixels.resize(rowBytes * height);
		for (UINT y = 0; y < height; ++y)
			memcpy(outPixels.data() + y * rowBytes, static_cast<const uint8_t*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch, rowBytes);
		m_Context->Unmap(staging.Get(), 0);
		return true;
	}

	std::shared_ptr<IFence> D3D11Device::CreateFence(const FenceDesc& desc)
	{
		// D3D11 has no fences: an EVENT query is the equivalent (see D3D11Fence)
		auto fence = Made<D3D11Fence>(desc);
		return fence->IsValid() ? fence : nullptr;
	}

	std::shared_ptr<ITextureReadback> D3D11Device::CreateTextureReadback()
	{
		return Made<D3D11Readback>();
	}

	std::shared_ptr<IQuery> D3D11Device::CreateQuery(const QueryDesc& desc)
	{
		auto query = Made<D3D11Query>(desc);
		if (!query->IsValid())
		{
			Log::Warning("RHI", "D3D11Device::CreateQuery - the device could not create the query");
			return nullptr;
		}
		return query;
	}


	void D3D11Device::Submit(ICommandBuffer* cmd)
	{
		// In D3D11, commands are immediately executed, so nothing to do here
	}

	void D3D11Device::Submit(ICommandBuffer** cmds, uint32_t count, IFence* signalFence)
	{
		//D3D11 note: commands execute immediately, so this is mostly a no-op
		// we process them for API compatibility
		for (uint32_t i = 0; i < count; i++)
		{
			Submit(cmds[i]); //call single submit for each command buffer
		}

		// the fence reaches its next value when the GPU has finished everything submitted so far
		if (signalFence)
			signalFence->Signal(signalFence->GetLastSignaledValue() + 1);
	}

	// Three, not two: with V-Sync a frame that takes a little longer than a refresh then goes on to the next one while the finished one waits
	// for the screen. With two there is nothing to draw into until the screen lets one go: a 20 ms frame came out at 30 a second, and the
	// graphics card stood idle for the rest of the time.
	static constexpr UINT kFlipBuffers = 3;

	void D3D11Device::Present()
	{
		// Without V-Sync and with tearing allowed a finished frame is shown at once; otherwise at the next refresh (V-Sync), or, without
		// tearing, at the compositor's next one. (A flip-model swap chain in a window cannot tear unless it was created to.)
		const UINT flags = (!m_VSync && m_Tearing) ? DXGI_PRESENT_ALLOW_TEARING : 0;
		if (m_Lost || !m_SwapChain) return;
		CheckLost(m_SwapChain->Present(m_VSync ? 1 : 0, flags));
		CheckLost(m_Device->GetDeviceRemovedReason());   // (Present may go on answering that all is well)
	}

	void D3D11Device::WaitIdle()
	{
		// D3D11 doesn't need explicit synchronization
	}

	void D3D11Device::Resize(uint32_t width, uint32_t height)
	{
		// a minimised window reports 0x0: there is nothing to resize to
		if (width == 0 || height == 0)
			return;

		m_Width = width;
		m_Height = height;

		if (m_Lost || !m_SwapChain) return;              // Renew makes them in that size

		// ResizeBuffers fails (DXGI_ERROR_INVALID_CALL) while anything still references the old buffers:
		// unbind the targets, drop our wrappers, then flush so the GPU really lets go of them.
		m_Context->OMSetRenderTargets(0, nullptr, nullptr);
		m_BackBuffer.reset();
		m_DepthStencil.reset();
		m_Context->ClearState();
		m_Context->Flush();

		const HRESULT hr = m_SwapChain->ResizeBuffers(m_FlipModel ? kFlipBuffers : 1, width, height, DXGI_FORMAT_R8G8B8A8_UNORM, m_SwapChainFlags);
		CheckLost(hr);
		if (m_Lost) return;
		if (FAILED(hr))
		{
			Log::Error("RHI", "D3D11Device::Resize: ResizeBuffers failed");
			return;
		}

		if (CreateBackBuffer()) return;
		CheckLost(m_Device->GetDeviceRemovedReason());
		if (!m_Lost)
			Log::Error("RHI", "D3D11Device::Resize: could not recreate the back buffer");
	}

	IGraphicsDevice::MemoryStats D3D11Device::GetMemoryStats() const
	{
		// Worked out when asked for: resources are made on loading threads too, so the device keeps no running sums. The textures count
		// themselves (atomically); nobody counts the buffers.
		MemoryStats stats{};
		Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
		m_Device.As(&dxgiDevice);

		if(dxgiDevice)
		{
			ComPtr<IDXGIAdapter> adapter;
			dxgiDevice->GetAdapter(&adapter);

			if (adapter)
			{
				DXGI_ADAPTER_DESC adapterDesc;
				adapter->GetDesc(&adapterDesc);

				stats.totalAllocated = adapterDesc.DedicatedVideoMemory;
				ComPtr<IDXGIAdapter3> adapter3;
				DXGI_QUERY_VIDEO_MEMORY_INFO info{};
				if (SUCCEEDED(adapter.As(&adapter3)) && SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)))
				{
					stats.inUse = static_cast<size_t>(info.CurrentUsage);
					stats.budget = static_cast<size_t>(info.Budget);
				}
			}
		}
		stats.textureMemory = D3D11Texture::LiveBytes();
		stats.textureCount = D3D11Texture::LiveCount();
		stats.totalUsed = stats.textureMemory;
		return stats;
	}

	uint64_t D3D11Device::GetTimestampFrequency() const
	{
		// D3D11 timestamp frequency
			// Query using ID3D11Query with D3D11_QUERY_TIMESTAMP_DISJOINT

		D3D11_QUERY_DESC queryDesc = {};
		queryDesc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;

		ComPtr<ID3D11Query> query;
		HRESULT hr = m_Device->CreateQuery(&queryDesc, &query);

		if (SUCCEEDED(hr))
		{
			m_Context->Begin(query.Get());
			m_Context->End(query.Get());

			D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjointData;
			while (m_Context->GetData(query.Get(), &disjointData, sizeof(disjointData), 0) == S_FALSE)
			{
				// Wait for data
			}

			if (!disjointData.Disjoint && disjointData.Frequency != 0)
				return disjointData.Frequency;
		}

		// Fallback: typical value is 10MHz
		return 10000000;
	}

	namespace
	{
		// The GPU to draw with: the high-performance one. A laptop with switchable graphics otherwise gets the integrated GPU (the
		// "default" adapter is the one the display hangs on). Windows' per-app graphics setting is honoured by the same call. Null when
		// no hardware adapter is found (then D3D11 picks).
		ComPtr<IDXGIAdapter1> PickAdapter()
		{
			ComPtr<IDXGIFactory1> factory;
			if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;

			ComPtr<IDXGIFactory6> factory6;
			if (SUCCEEDED(factory.As(&factory6)))
			{
				ComPtr<IDXGIAdapter1> adapter;
				for (UINT i = 0; SUCCEEDED(factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))); ++i)
				{
					DXGI_ADAPTER_DESC1 desc{};
					adapter->GetDesc1(&desc);
					if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) return adapter;
					adapter.Reset();
				}
			}

			// older Windows: the hardware adapter with the most video memory of its own
			ComPtr<IDXGIAdapter1> best, adapter;
			SIZE_T bestMemory = 0;
			for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i)
			{
				DXGI_ADAPTER_DESC1 desc{};
				adapter->GetDesc1(&desc);
				if (!(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && (!best || desc.DedicatedVideoMemory > bestMemory))
				{
					best = adapter;
					bestMemory = desc.DedicatedVideoMemory;
				}
				adapter.Reset();
			}
			return best;
		}

		std::string AdapterName(IDXGIAdapter1* adapter)
		{
			DXGI_ADAPTER_DESC1 desc{};
			if (!adapter || FAILED(adapter->GetDesc1(&desc))) return {};
			char name[256] = {};
			WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, name, sizeof(name) - 1, nullptr, nullptr);
			return name;
		}
	}

	namespace
	{
		// Whether this Windows lets a flip-model swap chain in a window show a frame mid-refresh (Windows 10 1703 and later, with a
		// driver that supports it).
		bool TearingSupported()
		{
			ComPtr<IDXGIFactory5> factory;
			if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
			BOOL allow = FALSE;
			return SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allow, sizeof(allow))) && allow;
		}
	}

	namespace { D3D11Device::Maker g_Maker; }
	void D3D11Device::SetMaker(Maker maker) { g_Maker = std::move(maker); }

	bool D3D11Device::CreateDeviceAndSwapChain(void* windowHandle, uint32_t width, uint32_t height)
	{
		// The flip model first: the compositor shows our buffer instead of copying it (the old blit model costs a full-screen copy a frame
		// and can hold Present back while the GPU is idle). Two buffers, the least the flip model takes. If Windows refuses it (before
		// Windows 10), the blit model as before.
		if (CreateDeviceAndSwapChain(windowHandle, width, height, true)) return true;
		Log::Warning("RHI", "the flip-model swap chain could not be created: using the blit model");
		return CreateDeviceAndSwapChain(windowHandle, width, height, false);
	}

	bool D3D11Device::CreateDeviceAndSwapChain(void* windowHandle, uint32_t width, uint32_t height, bool flipModel)
	{
		m_FlipModel = flipModel;
		m_Tearing = flipModel && TearingSupported();
		m_SwapChainFlags = m_Tearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

		DXGI_SWAP_CHAIN_DESC swapChainDesc = {};
		swapChainDesc.BufferDesc.Width = width;
		swapChainDesc.BufferDesc.Height = height;
		swapChainDesc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
		swapChainDesc.BufferDesc.RefreshRate.Numerator = 60;
		swapChainDesc.BufferDesc.RefreshRate.Denominator = 1;
		swapChainDesc.SampleDesc.Count = 1;
		swapChainDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
		swapChainDesc.BufferCount = flipModel ? kFlipBuffers : 1;
		swapChainDesc.OutputWindow = static_cast<HWND>(windowHandle);
		swapChainDesc.Windowed = TRUE;
		swapChainDesc.SwapEffect = flipModel ? DXGI_SWAP_EFFECT_FLIP_DISCARD : DXGI_SWAP_EFFECT_DISCARD;
		swapChainDesc.Flags = m_SwapChainFlags;

		D3D_FEATURE_LEVEL featureLevel;
		UINT flags = 0;
#ifdef _DEBUG
		flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
		// on the chosen adapter (its driver type must then be UNKNOWN); if that fails, wherever D3D11 likes
		ComPtr<IDXGIAdapter1> adapter = PickAdapter();
		if (m_Lost && m_Hardware && !adapter) return false;  // its driver is being replaced: not on Windows' stand-in meanwhile, which would stay
		ComPtr<ID3D11Device> device;                         // (m_Device is the lost one until this is made)
		HRESULT hr = g_Maker ? g_Maker(swapChainDesc, m_SwapChain.ReleaseAndGetAddressOf(), device.GetAddressOf(), m_Context.ReleaseAndGetAddressOf()) : E_FAIL;
		if (!g_Maker && adapter)
			hr = D3D11CreateDeviceAndSwapChain(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
				&swapChainDesc, m_SwapChain.ReleaseAndGetAddressOf(), device.ReleaseAndGetAddressOf(), &featureLevel, m_Context.ReleaseAndGetAddressOf());
		const bool picked = SUCCEEDED(hr);
		if (!picked && !g_Maker && !(m_Lost && m_Hardware))
		{
			adapter.Reset();
			hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION,
				&swapChainDesc, m_SwapChain.ReleaseAndGetAddressOf(), device.ReleaseAndGetAddressOf(), &featureLevel, m_Context.ReleaseAndGetAddressOf());
		}
		if (FAILED(hr)) return false;
		m_Hardware = picked;
		m_Device = device;

		// Alt + Enter is the window's (Window::SetFullScreen): DXGI's own answer changes the screen's mode
		if (ComPtr<IDXGIFactory> factory; SUCCEEDED(m_SwapChain->GetParent(IID_PPV_ARGS(&factory))))
			factory->MakeWindowAssociation(static_cast<HWND>(windowHandle), DXGI_MWA_NO_ALT_ENTER);

		// which GPU it is (the Statistics panel shows it)
		if (!adapter)
		{
			ComPtr<IDXGIDevice> dxgiDevice;
			ComPtr<IDXGIAdapter> used;
			if (SUCCEEDED(m_Device.As(&dxgiDevice)) && SUCCEEDED(dxgiDevice->GetAdapter(&used))) used.As(&adapter);
		}
		m_AdapterName = AdapterName(adapter.Get());
		return true;
	}

	bool D3D11Device::CreateBackBuffer()
	{
		// Wrap the swap chain's OWN buffer. The old code fetched it and then created an unrelated offscreen
		// texture, so everything the renderer drew went to a texture that was never presented.
		ComPtr<ID3D11Texture2D> swapChainBuffer;
		HRESULT hr = m_SwapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), &swapChainBuffer);
		if (FAILED(hr)) return false;

		ComPtr<ID3D11RenderTargetView> backBufferRTV;
		hr = m_Device->CreateRenderTargetView(swapChainBuffer.Get(), nullptr, backBufferRTV.GetAddressOf());
		if (FAILED(hr)) return false;

		TextureDesc desc;
		desc.width = m_Width;
		desc.height = m_Height;
		desc.format = TextureFormat::RGBA8_UNORM;
		desc.isRenderTarget = true;
		desc.debugName = "BackBuffer";

		try
		{
			m_BackBuffer = std::make_shared<D3D11Texture>(m_Device.Get(), swapChainBuffer.Get(), backBufferRTV.Get(), desc);

			// Create depth buffer
			desc.format = TextureFormat::D24_UNORM_S8_UINT;
			desc.isRenderTarget = false;
			desc.isDepthStencil = true;
			desc.debugName = "DepthStencil";
			m_DepthStencil = std::make_shared<D3D11Texture>(m_Device.Get(), desc);
		}
		catch (const std::exception& e)
		{
			// D3D11Texture reports failure by throwing. Turn it into the documented "return false" so
			// Initialize() fails cleanly instead of crashing with an unhandled exception.
			Log::Error("RHI", std::string("D3D11Device::CreateBackBuffer failed: ") + e.what());
			m_BackBuffer.reset();
			m_DepthStencil.reset();
			return false;
		}

		return true;
	}

	void D3D11Device::QueryCapabilities()
	{
		m_Capabilities.maxTextureSize = 16384;
		m_Capabilities.maxAnisotropy = 16;
		m_Capabilities.supportsCompute = true;
		m_Capabilities.supportsGeometryShaders = true;
		m_Capabilities.supportsTessellation = true;
		m_Capabilities.deviceName = m_AdapterName.empty() ? std::string("D3D11 Device") : m_AdapterName;
	}

	std::unique_ptr<IGraphicsDevice> GraphicsDeviceFactory::Create(GraphicsAPI api) {
		switch (api) {
		case GraphicsAPI::DirectX11:
			return std::make_unique<D3D11Device>();
		default:
			return nullptr;
		}
	}

}