#pragma once
// For tests: a graphics card that can be taken away. The engine gets a Direct3D 11 device that lies on a Direct3D 12 one
// (RHI::D3D11Device::SetMaker), and that one can be told to go (ID3D12Device5::RemoveDevice): everything then fails as it does when the driver is
// updated or hangs. Nothing else on the computer notices. Windows has only one Direct3D 12 device for each graphics card, and gives out the dead one
// as long as anybody has it: so the next one has to be an ordinary one (removable = false).
#include <d3d11.h>
#include <d3d11on12.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <wrl/client.h>

#pragma comment(lib, "d3d12.lib")

struct Devices
{
    bool removable = true;                       // the next one can be taken away
    int refuse = 0;                              // so many times there is none
    int made = 0;
    Microsoft::WRL::ComPtr<ID3D12Device5> below; // of the newest one, when it can be taken away
    IDXGISwapChain* chain = nullptr;             // ... and its swap chain (not held)
};
inline Devices g_Devices;

// As long as this is there Present says that all is well, whatever happened. So it was seen to do for as long as one cared to look, on a device that
// was gone. (It changes the swap chain's table of functions, and puts it back.)
class PresentSaysAllIsWell
{
public:
    PresentSaysAllIsWell() : m_Entry(*reinterpret_cast<void***>(g_Devices.chain) + 8), m_Real(*m_Entry) { Put(reinterpret_cast<void*>(&Present)); }
    ~PresentSaysAllIsWell() { Put(m_Real); }
private:
    static HRESULT STDMETHODCALLTYPE Present(IDXGISwapChain*, UINT, UINT) { return S_OK; }
    void Put(void* function)
    {
        DWORD was = 0;
        VirtualProtect(m_Entry, sizeof(void*), PAGE_READWRITE, &was);
        *m_Entry = function;
        VirtualProtect(m_Entry, sizeof(void*), was, &was);
    }
    void** m_Entry;
    void* m_Real;
};

inline HRESULT MakeRemovableDevice(const DXGI_SWAP_CHAIN_DESC& wanted, IDXGISwapChain** chain, ID3D11Device** device, ID3D11DeviceContext** context)
{
    g_Devices.below.Reset();
    if (g_Devices.refuse > 0) { --g_Devices.refuse; return DXGI_ERROR_DEVICE_REMOVED; }
    HRESULT hr;
    Microsoft::WRL::ComPtr<ID3D12Device5> below;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue;
    if (g_Devices.removable)
    {
        if (FAILED(hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&below)))) return hr;
        D3D12_COMMAND_QUEUE_DESC q{};
        if (FAILED(hr = below->CreateCommandQueue(&q, IID_PPV_ARGS(&queue)))) return hr;
        IUnknown* queues[] = { queue.Get() };
        if (FAILED(hr = D3D11On12CreateDevice(below.Get(), 0, nullptr, 0, queues, 1, 0, device, context, nullptr))) return hr;
    }
    else if (FAILED(hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, device, nullptr, context))) return hr;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    if (FAILED(hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return hr;
    DXGI_SWAP_CHAIN_DESC1 d{};
    d.Width = wanted.BufferDesc.Width;
    d.Height = wanted.BufferDesc.Height;
    d.Format = wanted.BufferDesc.Format;
    d.SampleDesc.Count = 1;
    d.BufferUsage = wanted.BufferUsage;
    d.BufferCount = wanted.BufferCount;
    d.SwapEffect = wanted.SwapEffect;
    d.Flags = wanted.Flags;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> made;
    if (FAILED(hr = factory->CreateSwapChainForHwnd(*device, wanted.OutputWindow, &d, nullptr, nullptr, &made)))
    {
        (*device)->Release(); *device = nullptr;
        (*context)->Release(); *context = nullptr;
        return hr;
    }
    *chain = made.Detach();
    g_Devices.chain = *chain;
    g_Devices.below = below;
    ++g_Devices.made;
    return S_OK;
}
