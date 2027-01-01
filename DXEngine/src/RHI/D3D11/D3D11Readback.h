#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
    // Bytes per pixel of the uncompressed colour formats a frame grab or a test reads; 0 = not readable this way
    UINT BytesPerPixel(DXGI_FORMAT format);

    // ITextureReadback: a few staging copies in turn, each mapped only once the GPU has finished it.
    class D3D11Readback final : public ITextureReadback, public D3D11Object
    {
    public:
        D3D11Readback(ID3D11Device* device, ID3D11DeviceContext* context) : m_Device(device), m_Context(context) {}
        void Request(ITexture* source) override;
        bool Latest(std::vector<uint8_t>& outPixels) override;

        // D3D11Object: pictures that were under way never arrive
        void Drop() override;
        bool Make(ID3D11Device* device) override;

    private:
        static constexpr int kCopies = 4;           // more pictures than a GPU is ever behind
        struct Copy { Microsoft::WRL::ComPtr<ID3D11Texture2D> texture; bool pending = false; };

        Microsoft::WRL::ComPtr<ID3D11Device> m_Device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> m_Context;
        Copy m_Copies[kCopies];
        int  m_Next = 0;                            // the copy to write next: also the oldest
    };
}
