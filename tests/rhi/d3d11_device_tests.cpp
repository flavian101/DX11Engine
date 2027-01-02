// ============================================================================
// d3d11_device_tests: the parts of the RHI that need a REAL D3D11 device: timestamps, V-Sync, reading a
// texture back and the GPU profiler end to end (window, swap chain, command buffer, Present).
//
// It needs a GPU (or any D3D11 driver). Where no device can be created it prints SKIPPED and exits 0, so it never breaks a
// machine without one. Not part of the GPU-free suites: run it by hand (ctest -L gpu) after touching src/RHI or the profiler.
// ============================================================================
#include "RHI/GraphicsDevice.h"
#include "RHI/D3D11/D3D11Query.h"
#include "renderer/Core/GpuProfiler.h"
#include <cstdio>
#include <windows.h>

using namespace DXEngine;
using namespace DXEngine::RHI;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

static void WaitReady(const IQuery& q) { for (int i = 0; i < 2000 && !q.IsReady(); ++i) Sleep(1); }

// ---------------------------------------------------------------- timestamps on a raw device
static bool TestTimestamps()
{
    ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx; D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr))
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, &fl, &ctx);
    if (FAILED(hr)) return false;

    // 4 slots, two written
    QueryDesc qd; qd.count = 4;
    D3D11Query ts(dev.Get(), ctx.Get(), qd);
    CHECK(ts.IsValid());
    CHECK(!ts.IsReady());                                 // the interval was never closed
    ts.Begin();
    ts.WriteTimestamp(0);
    ctx->Flush();
    ts.WriteTimestamp(1);
    ts.End();
    ctx->Flush();
    WaitReady(ts);
    CHECK(ts.IsReady());
    uint64_t data[5] = { 99, 99, 99, 99, 99 };
    CHECK(!ts.GetData(data, 8));                          // buffer too small
    CHECK(ts.GetData(data, sizeof(data)));
    CHECK(data[0] != 0);                                  // ticks per second
    CHECK(data[2] >= data[1]);                            // slot 1 was written after slot 0
    CHECK(data[3] == 0 && data[4] == 0);                  // never written: read 0, were not waited for

    ts.Begin(); ts.WriteTimestamp(2); ts.End(); ctx->Flush();   // a second interval starts clean
    WaitReady(ts);
    CHECK(ts.GetData(data, sizeof(data)) && data[1] == 0 && data[3] != 0);

    QueryDesc bad; bad.count = 0;
    CHECK(!D3D11Query(dev.Get(), ctx.Get(), bad).IsValid());
    return true;
}

// ---------------------------------------------------------------- the device, V-Sync, profiler
static bool TestDeviceAndProfiler()
{
    WNDCLASSA wc = {}; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(nullptr); wc.lpszClassName = "d3d11_device_tests";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("d3d11_device_tests", "d3d11_device_tests", WS_OVERLAPPEDWINDOW, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOW);

    std::shared_ptr<IGraphicsDevice> device(GraphicsDeviceFactory::Create(GraphicsAPI::DirectX11));
    if (!device || !device->Initialize(hwnd, 640, 480)) return false;

    CHECK(!device->IsVSync());                            // default: off, as before
    device->SetVSync(true);  CHECK(device->IsVSync());
    device->SetVSync(false); CHECK(!device->IsVSync());

    auto cmd = device->CreateCommandBuffer();
    GpuProfiler gpu;
    CHECK(gpu.Initialize(device) && gpu.IsAvailable());
    CHECK(!gpu.GetTimings().valid);

    for (int frame = 0; frame < 30; ++frame)
    {
        cmd->Begin();
        gpu.BeginFrame(*cmd);
        gpu.BeginScope(*cmd, "clear red");
        cmd->ClearRenderTarget(device->GetBackBuffer(), 1, 0, 0, 1);
        gpu.EndScope(*cmd);
        gpu.BeginScope(*cmd, "clear blue");
        cmd->ClearRenderTarget(device->GetBackBuffer(), 0, 0, 1, 1);
        gpu.EndScope(*cmd);
        gpu.EndFrame(*cmd);
        cmd->End();
        device->Submit(cmd.get());
        device->SetVSync(frame % 2 == 0);                 // both presentation intervals must work
        device->Present();
        if (frame == 0) CHECK(!gpu.GetTimings().valid);   // results arrive frames later, never in the same frame
        Sleep(2);
    }

    const GpuFrameTimings& t = gpu.GetTimings();
    CHECK(t.valid && t.scopes.size() == 2);
    if (t.scopes.size() == 2)
    {
        CHECK(t.scopes[0].name == "clear red" && t.scopes[1].name == "clear blue");
        CHECK(t.scopes[0].ms >= 0 && t.scopes[1].ms >= 0 && t.totalMs >= t.scopes[0].ms);
        std::printf("  GPU: %s %.4f ms, %s %.4f ms, total %.4f ms\n", t.scopes[0].name.c_str(), t.scopes[0].ms,
                    t.scopes[1].name.c_str(), t.scopes[1].ms, t.totalMs);
    }

    // switching off forgets the numbers; switching on measures again
    gpu.SetEnabled(false);
    cmd->Begin(); gpu.BeginFrame(*cmd); gpu.BeginScope(*cmd, "x"); gpu.EndScope(*cmd); gpu.EndFrame(*cmd); cmd->End();
    device->Submit(cmd.get()); device->Present();
    CHECK(!gpu.GetTimings().valid);
    gpu.SetEnabled(true);
    for (int i = 0; i < 12; ++i)
    {
        cmd->Begin(); gpu.BeginFrame(*cmd); gpu.BeginScope(*cmd, "again");
        cmd->ClearRenderTarget(device->GetBackBuffer(), 0, 1, 0, 1);
        gpu.EndScope(*cmd); gpu.EndFrame(*cmd); cmd->End();
        device->Submit(cmd.get()); device->Present(); Sleep(2);
    }
    CHECK(gpu.GetTimings().valid && gpu.GetTimings().scopes.size() == 1 && gpu.GetTimings().scopes[0].name == "again");

    // reading a texture back: clear the back buffer red, read it, the pixels are red
    {
        cmd->Begin();
        cmd->ClearRenderTarget(device->GetBackBuffer(), 1, 0, 0, 1);
        cmd->End();
        device->Submit(cmd.get());
        std::vector<uint8_t> pixels;
        CHECK(device->ReadTexture(device->GetBackBuffer(), 0, 0, pixels));
        CHECK(pixels.size() == size_t(640) * 480 * 4);                 // tightly packed rows, 4 bytes a pixel
        if (pixels.size() >= 4)
        {
            const bool rgba = pixels[0] == 255 && pixels[2] == 0, bgra = pixels[0] == 0 && pixels[2] == 255;   // either channel order
            CHECK((rgba || bgra) && pixels[1] == 0 && pixels[3] == 255);
            CHECK(pixels[pixels.size() - 4 + (rgba ? 0 : 2)] == 255);   // the last pixel too
        }
        CHECK(!device->ReadTexture(nullptr, 0, 0, pixels) && pixels.empty());
        CHECK(!device->ReadTexture(device->GetBackBuffer(), 5, 0, pixels));   // no such mip
        CHECK(!device->ReadTexture(device->GetBackBuffer(), 0, 3, pixels));   // no such slice
    }

    gpu.Shutdown(); cmd.reset(); device->Shutdown();
    DestroyWindow(hwnd);
    return true;
}

int main()
{
    if (!TestTimestamps() || !TestDeviceAndProfiler())
    {
        std::printf("d3d11_device_tests: SKIPPED (no D3D11 device could be created)\n");
        return 0;
    }
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("d3d11_device_tests: all passed\n");
    return 0;
}
