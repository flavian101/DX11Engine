#pragma once
#include "GraphicsTypes.h"
#include <memory>
#include <vector>

namespace DXEngine::RHI
{
	class IBuffer;
	class ITexture;
	class IPipeline;
	class ICommandBuffer;
	class ISampler;
	class IQuery;

	//Base class for all GPU resources
	class IGraphicsResource
	{
	public:
		virtual ~IGraphicsResource() = default;

		virtual const std::string& GetDebugName() const = 0;
		virtual void SetDebugName(const std::string& name) = 0;
		virtual bool IsValid()const = 0;     // it could be made. (Without a graphics card there is nothing in it, and it is valid all the same: IGraphicsDevice::IsLost)

		// The graphics card was reset, and what this buffer or texture held could not be put back: its maker makes it again
		// (TextureDesc::makerRefills), or it is written or drawn into anew for each frame anyway. False again once the CPU wrote it.
		virtual bool ContentsLost() const { return false; }
	};


	//Buffer Inteface
	class IBuffer : public IGraphicsResource
	{
	public:
		virtual ~IBuffer() = default;

		//Buffer Properties
		virtual size_t GetMemoryUsage() const = 0;
		virtual uint32_t GetStride()const = 0;

		//Data operations
		virtual bool Update(const void* data, uint32_t size, uint32_t offset = 0) = 0;
	};

	class ITexture : public IGraphicsResource
	{
	public:
		virtual ~ITexture() = default;

		//Texture properties
		virtual size_t GetMemoryUsage() const = 0;
		virtual TextureFormat GetFormat() const = 0;
		virtual uint32_t GetWidth()const = 0;
		virtual uint32_t GetHeight()const = 0;
		virtual uint32_t GetMipLevels()const = 0;

		//data Operations
		virtual bool Update(const void* data, uint32_t mipLevel = 0, uint32_t arraySlice = 0) = 0;
		// Writes a rectangle of mip 0 of an uncompressed 2D texture; 'data' holds just that rectangle, rows tightly packed. False when this
		// texture cannot (then Update the whole of it).
		virtual bool UpdateRegion(const void* data, uint32_t x, uint32_t y, uint32_t width, uint32_t height) { (void)data; (void)x; (void)y; (void)width; (void)height; return false; }
		virtual bool GenerateMips() = 0;

		//Binding
		virtual void* GetNativeHandle()const = 0; //platform-specific handle

		// Takes what 'other' (a 2D texture nobody else uses) holds, in place of its own: whoever has this texture sees that from now on,
		// and 'other' has what it held. Another size and format are fine. Between frames, on the thread that draws. False when it cannot.
		virtual bool TakeLevels(ITexture& other) { (void)other; return false; }
		// The finest level that is there (0: all of it is; TextureDesc::firstLevel). The levels before it cannot be read or written.
		virtual uint32_t GetFirstLevel() const { return 0; }

		// What its alpha says, for a picture that was loaded (ImageLoader sets it)
		TextureAlpha GetAlpha() const { return m_Alpha; }
		void SetAlpha(TextureAlpha alpha) { m_Alpha = alpha; }

	private:
		TextureAlpha m_Alpha = TextureAlpha::Unknown;
	};

	class ISampler : public IGraphicsResource
	{
	public:
		virtual ~ISampler() = default;
	};

	class IShader : public IGraphicsResource
	{
	public:
		virtual ~IShader() = default;

		virtual bool IsCompiled()const = 0;
	};

	//Render pipeline state Object
	class IPipeline : public IGraphicsResource
	{
	public:
		virtual ~IPipeline() = default;
	};

	//Timestamps, for GPU profiling
	class IQuery : public IGraphicsResource
	{
	public:
		virtual ~IQuery() = default;

		// A query holds QueryDesc::count slots. GetData writes uint64_t[count + 1]: [0] = ticks per second (0 when the measurement was
		// disjoint, e.g. the GPU clock changed: discard it), [1 + i] = the timestamp written to slot i (0 if never written). It returns
		// false, and writes nothing, when 'dataSize' is less than that and while the GPU has not finished.
		// ICommandBuffer::BeginQuery / EndQuery bracket the interval the timestamps are written in.
		virtual bool GetData(void* outData, size_t dataSize) = 0;
		virtual bool IsReady() const = 0;                   // would GetData succeed now (never blocks)
	};

	// Brings small textures back to the CPU without ever waiting for the GPU: what is asked for in one picture can be read some pictures
	// later. For values an editor shows (IGraphicsDevice::ReadTexture reads at once, and stalls).
	class ITextureReadback
	{
	public:
		virtual ~ITextureReadback() = default;
		// Asks for mip 0 of a 2D colour texture as it is now. Skipped while too many are under way.
		virtual void Request(ITexture* source) = 0;
		// The newest that has arrived since the last call, rows tightly packed. False, with nothing written, when none has.
		virtual bool Latest(std::vector<uint8_t>& outPixels) = 0;
	};

	//command Recording interface
	class ICommandBuffer
	{
	public:
		virtual ~ICommandBuffer() = default;

		//Recording state
		virtual void Begin() = 0;
		virtual void End() = 0;

		//Binding Operations
		virtual void SetPipeline(IPipeline* pipeline) = 0;
		virtual void SetVertexBuffer(IBuffer* buffer, uint32_t slot = 0, uint32_t offset = 0) = 0;
		virtual void SetIndexBuffer(IBuffer* buffer, uint32_t offset = 0) = 0;
		virtual void SetConstantBuffer(IBuffer* buffer, uint32_t slot = 0, ShaderStage stage = ShaderStage::Vertex) = 0;
		virtual void SetTexture(ITexture* texture, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) = 0;
		// Binds a Storage (structured) buffer for READING in a shader: StructuredBuffer<T> in register(t<slot>).
		// Shares the t# register space with textures, so keep engine-wide buffers out of the material range
		// (see SrvSlot in ConstantBufferTypes.h). nullptr unbinds the slot.
		virtual void SetBuffer(IBuffer* buffer, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) = 0;
		virtual void SetSampler(ISampler* sampler, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) = 0;

		//Drawing Commands
		virtual void Draw(uint32_t vertexCount, uint32_t startVertex = 0) = 0;
		virtual void DrawInstanced(uint32_t vertexCount, uint32_t instanceCount, uint32_t startVertex = 0, uint32_t startInstance = 0) = 0;
		virtual void DrawIndexedInstanced(uint32_t indexCount,
			uint32_t instanceCount, uint32_t startIndex,
			int32_t baseVertex = 0, uint32_t startInstance = 0) = 0;

		//render Targets
		virtual void SetRenderTarget(ITexture* colorTarget, ITexture* depthTarget = nullptr) = 0;
		// The same, and the depth may be read by a shader (SetTexture) while things are tested against it. Nothing may write it meanwhile.
		virtual void SetRenderTargetReadingDepth(ITexture* colorTarget, ITexture* depthTarget) { SetRenderTarget(colorTarget, depthTarget); }
		virtual void SetRenderTargets(ITexture** colorTargets, uint32_t count, ITexture* depthTarget = nullptr) = 0;
		// One mip level of one picture of a texture that has several (a render target): 'arraySlice' counts the faces of a cube, six for each
		// cube of an array of them (+X -X +Y -Y +Z -Z). The viewport is the caller's to set, to that mip level's size.
		virtual void SetRenderTargetSlice(ITexture* colorTarget, uint32_t mipLevel, uint32_t arraySlice) = 0;
		virtual void ClearRenderTarget(ITexture* target, float r, float g, float b, float a) = 0;
		virtual void ClearDepthStencil(ITexture* target, float depth, uint8_t stencil = 0) = 0;

		//viewPort and scissors
		virtual void SetViewport(const ViewportDesc& viewport) = 0;
		virtual void SetScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height) = 0;

		//Copy operations
		// The two have the same size and format. When only one has mip levels, its largest is copied (ITexture::GenerateMips makes the others).
		virtual void CopyTexture(ITexture* src, ITexture* dst) = 0;
		// One mip level of one picture into another texture's, of the same size there and the same format. Slices as in SetRenderTargetSlice.
		virtual void CopyTextureSlice(ITexture* src, uint32_t srcMip, uint32_t srcSlice, ITexture* dst, uint32_t dstMip, uint32_t dstSlice) = 0;

		//Query operations
		virtual void BeginQuery(IQuery* query) = 0;
		virtual void EndQuery(IQuery* query) = 0;
		virtual void WriteTimestamp(IQuery* query, uint32_t index) = 0;
	};

	//Main Device
	class IGraphicsDevice
	{
	public:
		virtual ~IGraphicsDevice() = default;

		//Initialzation
		virtual bool Initialize(void* windowHandle, uint32_t width, uint32_t height) = 0;
		virtual void Shutdown() = 0;

		//Resource creation
		virtual std::shared_ptr<IBuffer> CreateBuffer(const BufferDesc& desc) = 0;
		virtual std::shared_ptr<ITexture> CreateTexture(const TextureDesc& desc) = 0;
		virtual std::shared_ptr<IShader> CreateShader(const ShaderDesc& desc) = 0;
		virtual std::shared_ptr<IPipeline> CreatePipeline(const PipelineDesc& desc) = 0;
		virtual std::shared_ptr<ISampler> CreateSampler(const SamplerDesc& desc) = 0;
		virtual std::shared_ptr<IQuery> CreateQuery(const QueryDesc& desc) = 0;
		virtual std::shared_ptr<ITextureReadback> CreateTextureReadback() = 0;


		//command submission
		virtual std::shared_ptr<ICommandBuffer> CreateCommandBuffer() = 0;
		virtual void Submit(ICommandBuffer* cmd) = 0;

		virtual void Present() = 0;

		//Device Info
		virtual GraphicsAPI GetAPI() const = 0;
		virtual const DeviceCapability& GetCapabilities() const = 0;
		virtual void* GetnativeDevice() const = 0;

		//SwapChain Management
		virtual void Resize(uint32_t width, uint32_t height) = 0;
		virtual ITexture* GetBackBuffer() = 0;
		virtual ITexture* GetDepthBuffer() = 0; // owned by the device, recreated on Resize: fetch every frame, never cache
		virtual uint32_t GetBackBufferWidth() const = 0;
		virtual uint32_t GetBackBufferHeight() const = 0;

		// Memory management
		struct MemoryStats
		{
			size_t textureMemory;
			uint32_t textureCount;
			size_t   inUse;          // of the graphics card's own memory, by this program (0: Windows does not say)
			size_t   budget;         // and how much of it Windows lets this program have; past it, things are moved out and back, which stutters
		};
		virtual MemoryStats GetMemoryStats() const = 0;

		// Presentation interval: true waits for the display's vertical blank (no tearing, frame rate capped to the refresh
		// rate), false presents at once. Takes effect at the next Present().
		virtual void SetVSync(bool enabled) = 0;
		virtual bool IsVSync() const = 0;

		// Reads one mip level / array slice of a 2D texture back to the CPU: rows tightly packed (width * bytes per pixel, no
		// padding), blocking until the GPU has finished with it. A frame grab, a picking pass, a test. Returns false, with
		// 'outPixels' empty, for what it cannot read: depth formats, block-compressed formats, multisampled or 3D textures,
		// a mip or slice that does not exist. Slow (it stalls the GPU): never per frame in a game.
		virtual bool ReadTexture(ITexture* texture, uint32_t mipLevel, uint32_t arraySlice, std::vector<uint8_t>& outPixels) = 0;

		// The graphics card is gone: its driver was updated, or hung and was started again, or the card was unplugged. Noticed at Present and
		// Resize. Nothing throws because of it: what is made meanwhile is empty until Renew.
		virtual bool IsLost() const { return false; }
		// Between two frames, on the thread that draws: starts again on the card that is there now. Every buffer, texture, shader, pipeline
		// and query that was made stays the same object and works again; who holds one need not know. Contents: see
		// IGraphicsResource::ContentsLost. False: not possible yet (a driver takes seconds to be updated), ask again in a moment; until then
		// there is no back buffer.
		virtual bool Renew() { return false; }

	};

	class GraphicsDeviceFactory
	{
	public:
		static std::unique_ptr<IGraphicsDevice> Create(GraphicsAPI api);
	};
}
