#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
	using Microsoft::WRL::ComPtr;

	// Direct3D 11 draws at once: each command here goes straight to the one device context, on the thread that draws. Nothing is recorded, so
	// Begin, End and IGraphicsDevice::Submit have nothing to do; they mark where the commands of a picture start and stop.
	class D3D11CommandBuffer :public ICommandBuffer, public D3D11Object
	{
	public:
		explicit D3D11CommandBuffer(ID3D11Device* device);
		~D3D11CommandBuffer() override = default;

		void Begin() override {}
		void End() override {}

		//D3D11Object
		void Drop() override { m_Context.Reset(); }
		bool Make(ID3D11Device* device) override { device->GetImmediateContext(m_Context.ReleaseAndGetAddressOf()); return true; }


		//Binding
		void SetPipeline(IPipeline* pipeline) override;
		void SetVertexBuffer(IBuffer* buffer, uint32_t slot = 0, uint32_t offset = 0) override;
		void SetIndexBuffer(IBuffer* buffer, uint32_t offset = 0) override;
		void SetConstantBuffer(IBuffer* buffer, uint32_t slot = 0, ShaderStage stage = ShaderStage::Vertex) override;
		void SetTexture(ITexture* texture, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) override;
		void SetBuffer(IBuffer* buffer, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) override;
		void SetSampler(ISampler* sampler, uint32_t slot = 0, ShaderStage stage = ShaderStage::Pixel) override;

		//Drawing Commands
		virtual void Draw(uint32_t vertexCount, uint32_t startVertex = 0)override;
		virtual void DrawInstanced(uint32_t vertexCount, uint32_t instanceCount, uint32_t startVertex = 0, uint32_t startInstance = 0)override;
		virtual void DrawIndexedInstanced(uint32_t indexCount,
			uint32_t instanceCount, uint32_t startIndex,
			int32_t baseVertex = 0, uint32_t startInstance = 0)override;

		//render Targets
		virtual void SetRenderTarget(ITexture* colorTarget, ITexture* depthTarget = nullptr)override;
		void SetRenderTargetReadingDepth(ITexture* colorTarget, ITexture* depthTarget) override;
		virtual void SetRenderTargets(ITexture** colorTargets, uint32_t count, ITexture* depthTarget = nullptr)override;
		virtual void ClearRenderTarget(ITexture* target, float r, float g, float b, float a) override;
		virtual void ClearDepthStencil(ITexture* target, float depth, uint8_t stencil = 0) override;

		//viewPort and scissors
		virtual void SetViewport(const ViewportDesc& viewport)override;
		virtual void SetScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height)override;

		//Copy operations
		virtual void CopyTexture(ITexture* src, ITexture* dst) override;
		virtual void CopyTextureSlice(ITexture* src, uint32_t srcMip, uint32_t srcSlice, ITexture* dst, uint32_t dstMip, uint32_t dstSlice) override;
		virtual void SetRenderTargetSlice(ITexture* colorTarget, uint32_t mipLevel, uint32_t arraySlice) override;

		//Query operations
		virtual void BeginQuery(IQuery* query) override;
		virtual void EndQuery(IQuery* query) override;
		virtual void WriteTimestamp(IQuery* query, uint32_t index) override;

	private:
		ComPtr<ID3D11DeviceContext> m_Context;
	};
}
