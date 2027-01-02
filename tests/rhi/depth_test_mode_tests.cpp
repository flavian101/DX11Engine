// ============================================================================
// depth_test_mode_tests: every DepthTestMode draws what its name says. Three columns are drawn over a depth of 0.5: one nearer, one at the
// very same depth, one farther. Which of them are in the picture afterwards, and what the depth buffer holds, is different for each mode.
// (GreaterEqual, NotEqual and Always were once taken for Less: a material could be set to them and was drawn with another test.)
//
// Needs a D3D11 device. Where none can be created it prints SKIPPED and exits 0. Run by hand (ctest -L gpu).
// ============================================================================
#include "RHI/GraphicsDevice.h"
#include <array>
#include <cstdio>
#include <vector>
#include <windows.h>

using namespace DXEngine::RHI;

static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)

namespace
{
    constexpr uint32_t kColumn = 8, kWidth = 3 * kColumn, kHeight = 8;
    constexpr float    kThere = 0.5f;                       // the depth that is drawn over
    // Column 0 is nearer, 1 as far, 2 farther. A 32-bit float holds these exactly, so "the same depth" is the same, bit for bit.
    const char* const  kColumns = "static const float kDepth[3] = { 0.25, 0.5, 0.75 };\n";

    // all of the picture's pixels in one column are this much red (0 or 255); -1 when they differ
    int Red(const std::vector<uint8_t>& rgba, uint32_t column)
    {
        const int first = rgba[static_cast<size_t>(column) * kColumn * 4];
        for (uint32_t y = 0; y < kHeight; ++y)
            for (uint32_t x = column * kColumn; x < (column + 1) * kColumn; ++x)
                if (rgba[(static_cast<size_t>(y) * kWidth + x) * 4] != first) return -1;
        return first;
    }

    struct Expected { DepthTestMode mode; const char* name; std::array<bool, 3> drawn; };
    constexpr Expected kModes[] = {                     //  nearer, same, farther
        { DepthTestMode::None,         "None",         { true,  true,  true  } },
        { DepthTestMode::Less,         "Less",         { true,  false, false } },
        { DepthTestMode::LessEqual,    "LessEqual",    { true,  true,  false } },
        { DepthTestMode::Greater,      "Greater",      { false, false, true  } },
        { DepthTestMode::GreaterEqual, "GreaterEqual", { false, true,  true  } },
        { DepthTestMode::Equal,        "Equal",        { false, true,  false } },
        { DepthTestMode::NotEqual,     "NotEqual",     { true,  false, true  } },
        { DepthTestMode::Always,       "Always",       { true,  true,  true  } } };
    static_assert(std::size(kModes) == static_cast<size_t>(DepthTestMode::Always) + 1, "a new DepthTestMode needs a row here");

    void TestModes(IGraphicsDevice& device)
    {
        ShaderDesc program;
        program.debugName = "three columns";
        program.stage = ShaderStage::Vertex;
        program.sourceCode = std::string(kColumns) +
            "float4 main(uint id : SV_VertexID) : SV_Position\n"
            "{\n"
            "    static const float2 kCorner[6] = { {0, 0}, {1, 0}, {0, 1}, {0, 1}, {1, 0}, {1, 1} };\n"
            "    const uint column = id / 6;\n"
            "    const float2 at = kCorner[id % 6];\n"
            "    return float4((column + at.x) * 2.0 / 3.0 - 1.0, at.y * 2.0 - 1.0, kDepth[column], 1.0);\n"
            "}\n";
        const auto columns = device.CreateShader(program);
        program.stage = ShaderStage::Pixel;
        program.debugName = "red";
        program.sourceCode = "float4 main() : SV_Target { return float4(1, 0, 0, 1); }";
        const auto red = device.CreateShader(program);

        // Depth cannot be read back: it is drawn into a colour. Red where a column left its own depth, black where 0.5 is still there.
        // (The column in the middle has the same depth either way.)
        program.stage = ShaderStage::Vertex;
        program.debugName = "all of it";
        program.sourceCode = "float4 main(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? 3 : -1, 0, 1); }";
        const auto all = device.CreateShader(program);
        program.stage = ShaderStage::Pixel;
        program.debugName = "what the depth is";
        program.sourceCode = std::string(kColumns) +
            "Texture2D<float> depth : register(t0);\n"
            "float4 main(float4 at : SV_Position) : SV_Target\n"
            "{\n"
            "    const float d = depth.Load(int3(at.xy, 0)), own = kDepth[uint(at.x) / " + std::to_string(kColumn) + "];\n"
            "    return d == own && own != 0.5 ? float4(1, 0, 0, 1) : d == 0.5 ? float4(0, 0, 0, 1) : float4(0.5, 0, 0, 1);\n"
            "}\n";
        const auto shown = device.CreateShader(program);
        CHECK(columns && red && all && shown && columns->IsValid() && red->IsValid() && all->IsValid() && shown->IsValid());
        if (fails) return;

        TextureDesc size;
        size.width = kWidth;
        size.height = kHeight;
        size.isRenderTarget = true;
        size.debugName = "picture";
        const auto picture = device.CreateTexture(size);
        size.isRenderTarget = false;
        size.isDepthStencil = true;
        size.format = TextureFormat::D32_FLOAT;
        size.debugName = "depth";
        const auto depth = device.CreateTexture(size);
        CHECK(picture && depth);
        if (fails) return;

        PipelineDesc desc;
        desc.rasterizer.cullMode = CullMode::None;
        desc.vertexShader = all.get();
        desc.pixelShader = shown.get();
        desc.depthTest = DepthTestMode::None;
        desc.depthWrite = false;
        const auto showDepth = device.CreatePipeline(desc);

        const auto cmd = device.CreateCommandBuffer();
        ViewportDesc viewport;
        viewport.width = static_cast<float>(kWidth);
        viewport.height = static_cast<float>(kHeight);
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        for (const Expected& expected : kModes)
        {
            desc.vertexShader = columns.get();
            desc.pixelShader = red.get();
            desc.depthTest = expected.mode;
            desc.depthWrite = true;
            desc.debugName = expected.name;
            const auto pipeline = device.CreatePipeline(desc);
            CHECK(pipeline && pipeline->IsValid());
            if (!pipeline) continue;

            std::vector<uint8_t> drawn, left;
            cmd->Begin();
            cmd->ClearRenderTarget(picture.get(), 0, 0, 0, 1);
            cmd->ClearDepthStencil(depth.get(), kThere);
            cmd->SetRenderTarget(picture.get(), depth.get());
            cmd->SetViewport(viewport);
            cmd->SetPipeline(pipeline.get());
            cmd->Draw(18);
            cmd->End();
            device.Submit(cmd.get());
            CHECK(device.ReadTexture(picture.get(), 0, 0, drawn));

            cmd->Begin();
            cmd->SetRenderTarget(picture.get(), nullptr);
            cmd->SetPipeline(showDepth.get());
            cmd->SetTexture(depth.get(), 0, ShaderStage::Pixel);
            cmd->Draw(3);
            cmd->SetTexture(nullptr, 0, ShaderStage::Pixel);
            cmd->End();
            device.Submit(cmd.get());
            CHECK(device.ReadTexture(picture.get(), 0, 0, left));
            if (drawn.size() != static_cast<size_t>(kWidth) * kHeight * 4 || left.size() != drawn.size()) { CHECK(!"the picture could not be read"); continue; }

            const char* const where[3] = { "nearer", "same depth", "farther" };
            for (uint32_t c = 0; c < 3; ++c)
            {
                // None draws everything and leaves the depth alone: D3D11 writes no depth when it does not test.
                const bool writes = expected.drawn[c] && expected.mode != DepthTestMode::None && c != 1;
                const int pixels = Red(drawn, c), held = Red(left, c);
                if (pixels != (expected.drawn[c] ? 255 : 0) || held != (writes ? 255 : 0))
                {
                    std::printf("FAIL %s, %s: %s, depth %s\n", expected.name, where[c],
                                pixels == 255 ? "drawn" : pixels == 0 ? "not drawn" : "partly drawn", held == 255 ? "written" : held == 0 ? "as it was" : "neither");
                    ++fails;
                }
            }
        }
    }
}

int main()
{
    HWND window = CreateWindowExA(0, "STATIC", "depth test modes", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, nullptr, nullptr, GetModuleHandleA(nullptr), nullptr);
    const std::shared_ptr<IGraphicsDevice> device(GraphicsDeviceFactory::Create(GraphicsAPI::DirectX11));
    if (!window || !device || !device->Initialize(window, 320, 240)) { std::printf("SKIPPED: no D3D11 device\n"); return 0; }

    TestModes(*device);

    device->Shutdown();
    DestroyWindow(window);
    if (fails) { std::printf("%d check(s) failed\n", fails); return 1; }
    std::printf("depth_test_mode_tests: all passed\n");
    return 0;
}
