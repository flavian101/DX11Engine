#include "dxpch.h"
#include "core/Log.h"
#include "D3D11CommandBuffer.h"
#include "D3D11Query.h"
#include "D3D11Pipeline.h"
#include "D3D11Shader.h"
#include "D3D11Buffer.h"
#include "D3D11Texture.h"
#include "D3D11Sampler.h"

// Something may be empty for the rest of the frame in which the device was lost (D3D11Object): then nothing happens here. Binding an empty one
// unbinds.
namespace DXEngine::RHI
{
	// Binds a shader resource view (of a texture or a structured buffer) to one stage.
	static void BindSRV(ID3D11DeviceContext* context, ShaderStage stage, UINT slot, ID3D11ShaderResourceView* srv)
	{
		if (stage == ShaderStage::Vertex) context->VSSetShaderResources(slot, 1, &srv);
		else                              context->PSSetShaderResources(slot, 1, &srv);
	}

	static bool Empty(IBuffer* buffer) { return !static_cast<D3D11Buffer*>(buffer)->GetD3D11Buffer(); }
	static bool Empty(ITexture* texture) { return !static_cast<D3D11Texture*>(texture)->GetD3D11Texture2D() && !static_cast<D3D11Texture*>(texture)->GetSRV(); }

	D3D11CommandBuffer::D3D11CommandBuffer(ID3D11Device* device)
	{
		if (device) Make(device);
	}
	void D3D11CommandBuffer::SetPipeline(IPipeline* pipeline)
	{
		auto* d3d11Pipeline = static_cast<D3D11Pipeline*>(pipeline);
		// Executes IMMEDIATELY, not recorded

		m_Context->IASetInputLayout(d3d11Pipeline->GetInputLayout());
		m_Context->IASetPrimitiveTopology(d3d11Pipeline->GetTopology()); // was never set anywhere: draws used an undefined topology
		m_Context->RSSetState(d3d11Pipeline->GetRasterizerState());
		m_Context->OMSetDepthStencilState(d3d11Pipeline->GetDepthStencilState(), 0);
		m_Context->OMSetBlendState(d3d11Pipeline->GetBlendState(), nullptr, 0xffffffff);

		//set Shaders from pipeline Desc
		auto& desc = d3d11Pipeline->GetDesc();
		if (desc.vertexShader) {
			auto* vs = static_cast<D3D11Shader*>(desc.vertexShader);
			m_Context->VSSetShader(static_cast<ID3D11VertexShader*>(vs->GetD3D11Shader()), nullptr, 0);
		}
		if (desc.pixelShader) {
			auto* ps = static_cast<D3D11Shader*>(desc.pixelShader);
			m_Context->PSSetShader(static_cast<ID3D11PixelShader*>(ps->GetD3D11Shader()), nullptr, 0);
		}
		else {
			// A depth-only pipeline: UNBIND the previous pipeline's pixel shader, otherwise it keeps running
			// (and reading its textures) for every shadow-map pixel.
			m_Context->PSSetShader(nullptr, nullptr, 0);
		}
	}
	void D3D11CommandBuffer::SetVertexBuffer(IBuffer* buffer, uint32_t slot, uint32_t offset)
	{
		auto* d3d11Buffer = static_cast<D3D11Buffer*>(buffer);
		ID3D11Buffer* vb = d3d11Buffer->GetD3D11Buffer();
		UINT stride = d3d11Buffer->GetStride();
		m_Context->IASetVertexBuffers(slot, 1, &vb, &stride, &offset);
	}
	void D3D11CommandBuffer::SetIndexBuffer(IBuffer* buffer, uint32_t offset)
	{
		auto* d3d11Buffer = static_cast<D3D11Buffer*>(buffer);

		// The format must match how the buffer was filled. MeshBuffers creates 16-bit index buffers
		// (stride 2) for IndexType::UInt16 and 32-bit ones (stride 4) otherwise. The format used to be
		// hard-coded to R32_UINT, so every 16-bit mesh was read as 32-bit: the draw saw half as many
		// indices as it asked for ("Index buffer has not enough space") and drew garbage.
		const DXGI_FORMAT format = (buffer->GetStride() == 2) ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT;
		m_Context->IASetIndexBuffer(d3d11Buffer->GetD3D11Buffer(), format, offset);
	}
	void D3D11CommandBuffer::SetConstantBuffer(IBuffer* buffer, uint32_t slot, ShaderStage stage)
	{
		auto* d3d11Buffer = static_cast<D3D11Buffer*>(buffer);
		ID3D11Buffer* cb = d3d11Buffer->GetD3D11Buffer();
		if (stage == ShaderStage::Vertex) m_Context->VSSetConstantBuffers(slot, 1, &cb);
		else                              m_Context->PSSetConstantBuffers(slot, 1, &cb);
	}
	void D3D11CommandBuffer::SetTexture(ITexture* texture, uint32_t slot, ShaderStage stage)
	{
		auto* d3d11Texture = static_cast<D3D11Texture*>(texture);
		ID3D11ShaderResourceView* srv = d3d11Texture ? d3d11Texture->GetSRV() : nullptr;
		BindSRV(m_Context.Get(), stage, slot, srv);
	}
	void D3D11CommandBuffer::SetBuffer(IBuffer* buffer, uint32_t slot, ShaderStage stage)
	{
		ID3D11ShaderResourceView* srv = nullptr;
		if (buffer)
		{
			srv = static_cast<D3D11Buffer*>(buffer)->GetSRV();
			if (!srv && !Empty(buffer))
			{
				// Not a Storage buffer. Unbind instead of leaving a stale resource in the slot.
				Log::Warning("RHI", "D3D11CommandBuffer::SetBuffer: the buffer has no shader resource view (BufferType::Storage required)");
				assert(false && "SetBuffer needs a BufferType::Storage buffer");
			}
		}
		BindSRV(m_Context.Get(), stage, slot, srv);
	}
	void D3D11CommandBuffer::SetSampler(ISampler* sampler, uint32_t slot, ShaderStage stage)
	{
		if (!sampler)
		{
			Log::Trace("RHI", "Setting null sampler. This will unbind any sampler at this slot.");
			return;
		}
		auto* d3d11Sampler = static_cast<D3D11Sampler*>(sampler);
		ID3D11SamplerState* ss = d3d11Sampler->GetD3D11Sampler();
		if (stage == ShaderStage::Vertex) m_Context->VSSetSamplers(slot, 1, &ss);
		else                              m_Context->PSSetSamplers(slot, 1, &ss);
	}
	//draw commands 
	void D3D11CommandBuffer::Draw(uint32_t vertexCount, uint32_t startVertex) {
		m_Context->Draw(vertexCount, startVertex);
	}

	void D3D11CommandBuffer::DrawInstanced(uint32_t vertexCount, uint32_t instanceCount,
		uint32_t startVertex, uint32_t startInstance) {
		m_Context->DrawInstanced(vertexCount, instanceCount, startVertex, startInstance);
	}

	void D3D11CommandBuffer::DrawIndexedInstanced(uint32_t indexCount, uint32_t instanceCount,
		uint32_t startIndex, int32_t baseVertex,
		uint32_t startInstance) {
		m_Context->DrawIndexedInstanced(indexCount, instanceCount, startIndex, baseVertex, startInstance);
	}
	//configure render targets
	void D3D11CommandBuffer::SetRenderTarget(ITexture* colorTarget, ITexture* depthTarget)
	{
		ID3D11RenderTargetView* rtv = colorTarget ? static_cast<D3D11Texture*>(colorTarget)->GetRTV() : nullptr;

		ID3D11DepthStencilView* dsv = depthTarget ?
			static_cast<D3D11Texture*>(depthTarget)->GetDSV() : nullptr;

		m_Context->OMSetRenderTargets(1, &rtv, dsv);
	}
	void D3D11CommandBuffer::SetRenderTargetReadingDepth(ITexture* colorTarget, ITexture* depthTarget)
	{
		ID3D11RenderTargetView* rtv = colorTarget ? static_cast<D3D11Texture*>(colorTarget)->GetRTV() : nullptr;
		m_Context->OMSetRenderTargets(1, &rtv, depthTarget ? static_cast<D3D11Texture*>(depthTarget)->GetReadOnlyDSV() : nullptr);
	}
	void D3D11CommandBuffer::SetRenderTargets(ITexture** colorTargets, uint32_t count, ITexture* depthTarget)
	{
		std::vector<ID3D11RenderTargetView*> rtvs(count);

		for (uint32_t i = 0; i < count; ++i)
		{
			if (colorTargets[i])
			{
				auto* d3d11Texture = static_cast<D3D11Texture*>(colorTargets[i]);
				rtvs[i] = d3d11Texture->GetRTV();
			}
			else
			{
				rtvs[i] = nullptr;
			}
		}

		ID3D11DepthStencilView* dsv = nullptr;
		if (depthTarget)
		{
			auto* d3d11DepthTexture = static_cast<D3D11Texture*>(depthTarget);
			dsv = d3d11DepthTexture->GetDSV();
		}

		m_Context->OMSetRenderTargets(count, rtvs.data(), dsv);
	}
	void D3D11CommandBuffer::SetRenderTargetSlice(ITexture* colorTarget, uint32_t mipLevel, uint32_t arraySlice)
	{
		ID3D11RenderTargetView* rtv = colorTarget ? static_cast<D3D11Texture*>(colorTarget)->GetSliceRTV(mipLevel, arraySlice) : nullptr;
		if (colorTarget && !Empty(colorTarget) && !rtv)
			Log::Warning("RHI", "SetRenderTargetSlice: '" + colorTarget->GetDebugName() + "' has no such mip level or slice to draw into.");
		m_Context->OMSetRenderTargets(1, &rtv, nullptr);
	}
	void D3D11CommandBuffer::ClearRenderTarget(ITexture* target, float r, float g, float b, float a)
	{
		float color[4] = { r,g,b,a };
		if (ID3D11RenderTargetView* view = static_cast<D3D11Texture*>(target)->GetRTV()) m_Context->ClearRenderTargetView(view, color);
	}
	void D3D11CommandBuffer::ClearDepthStencil(ITexture* target, float depth, uint8_t stencil)
	{
		// Only a format WITH a stencil plane may be cleared with D3D11_CLEAR_STENCIL. Depth-only formats (D32_FLOAT:
		// the shadow atlas) would make the debug layer complain, so the flag follows the format.
		UINT flags = D3D11_CLEAR_DEPTH;
		if (target->GetFormat() == TextureFormat::D24_UNORM_S8_UINT)
			flags |= D3D11_CLEAR_STENCIL;

		if (ID3D11DepthStencilView* view = static_cast<D3D11Texture*>(target)->GetDSV()) m_Context->ClearDepthStencilView(view, flags, depth, stencil);
	}
	void D3D11CommandBuffer::SetViewport(const ViewportDesc& viewport)
	{
		D3D11_VIEWPORT vp = {};
		vp.TopLeftX = viewport.x;
		vp.TopLeftY = viewport.y;
		vp.Width = viewport.width;
		vp.Height = viewport.height;
		vp.MinDepth = viewport.minDepth;
		vp.MaxDepth = viewport.maxDepth;
		m_Context->RSSetViewports(1, &vp);
	}
	void D3D11CommandBuffer::SetScissor(uint32_t x, uint32_t y, uint32_t width, uint32_t height)
	{
		D3D11_RECT rect = { (LONG)x, (LONG)y, (LONG)(x + width), (LONG)(y + height) };
		m_Context->RSSetScissorRects(1, &rect);
	}
	void D3D11CommandBuffer::CopyTextureSlice(ITexture* src, uint32_t srcMip, uint32_t srcSlice, ITexture* dst, uint32_t dstMip, uint32_t dstSlice)
	{
		if (!src || !dst)
		{
			Log::Warning("RHI", "CopyTextureSlice called with a null texture.");
			return;
		}
		if (Empty(src) || Empty(dst)) return;
		m_Context->CopySubresourceRegion(static_cast<D3D11Texture*>(dst)->GetD3D11Texture2D(), D3D11CalcSubresource(dstMip, dstSlice, dst->GetMipLevels()), 0, 0, 0,
			static_cast<D3D11Texture*>(src)->GetD3D11Texture2D(), D3D11CalcSubresource(srcMip, srcSlice, src->GetMipLevels()), nullptr);
	}
	void D3D11CommandBuffer::CopyTexture(ITexture* src, ITexture* dst)
	{
		if (!src)
		{
			Log::Warning("RHI", "CopyTexture called with null source texture.");
			return;
		}
		if (!dst)
		{
			Log::Warning("RHI", "CopyTexture called with null destination texture.");
			return;
		}

		if (Empty(src) || Empty(dst)) return;
		auto* d3d11Src = static_cast<D3D11Texture*>(src);
		auto* d3d11Dst = static_cast<D3D11Texture*>(dst);
		if (src->GetMipLevels() != dst->GetMipLevels())
			m_Context->CopySubresourceRegion(d3d11Dst->GetD3D11Texture2D(), 0, 0, 0, 0, d3d11Src->GetD3D11Texture2D(), 0, nullptr);
		else
			m_Context->CopyResource(d3d11Dst->GetD3D11Texture2D(), d3d11Src->GetD3D11Texture2D());
	}
	void D3D11CommandBuffer::BeginQuery(IQuery* query)
	{
		if (query) static_cast<D3D11Query*>(query)->Begin();
	}

	void D3D11CommandBuffer::EndQuery(IQuery* query)
	{
		if (query) static_cast<D3D11Query*>(query)->End();
	}

	void D3D11CommandBuffer::WriteTimestamp(IQuery* query, uint32_t index)
	{
		if (query) static_cast<D3D11Query*>(query)->WriteTimestamp(index);
	}
}
