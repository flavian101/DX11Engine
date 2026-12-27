// ShaderBytecodeCache: compiled shaders on disk. The name follows everything the result depends on; a file that is not whole is not used.
// Then through the device: the second time nothing is compiled, a changed define or a damaged file is. (The software device: no GPU.)
#include "RHI/D3D11/D3D11Shader.h"
#include "RHI/D3D11/ShaderBytecodeCache.h"
#include <cstdio>
#include <d3d11.h>
#include <filesystem>
#include <fstream>
#include <set>
#include <wrl/client.h>

using namespace DXEngine;
namespace fs = std::filesystem;
namespace Cache = DXEngine::RHI::ShaderBytecodeCache;

static int g_failures = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++g_failures; } } while (0)

int main()
{
    const fs::path root = fs::temp_directory_path() / "dxengine_shader_cache_tests_files";
    std::error_code ec;
    fs::remove_all(root, ec);

    const std::string text = "float4 main() : SV_Target { return 1; }", other = "float4 main() : SV_Target { return 0; }";
    CHECK(Cache::FileFor(text.data(), text.size(), "main", "ps_5_0", 0).empty());            // off
    Cache::SetDirectory(root.generic_string());
    const std::string file = Cache::FileFor(text.data(), text.size(), "main", "ps_5_0", 0);
    CHECK(!file.empty() && file == Cache::FileFor(text.data(), text.size(), "main", "ps_5_0", 0));
    CHECK(std::set<std::string>({ file, Cache::FileFor(other.data(), other.size(), "main", "ps_5_0", 0), Cache::FileFor(text.data(), text.size(), "Main", "ps_5_0", 0),
                                  Cache::FileFor(text.data(), text.size(), "main", "vs_5_0", 0), Cache::FileFor(text.data(), text.size(), "main", "ps_5_0", 1) }).size() == 5);

    std::vector<uint8_t> bytes;
    {   // the same shader in another folder is the same shader; one more line of it is not
        const auto named = [](const std::string& t) { return Cache::FileFor(t.data(), t.size(), "main", "ps_5_0", 0); };
        const auto in = [](const std::string& folder) { return "#line 1 \"" + folder + "a.hlsl\"\nfloat a;\n#line 1 \"" + folder + "b.hlsli\"\nfloat b;\n"; };
        CHECK(named(in("D:/engine/")) == named(in("C:/game/")) && named(in("D:/engine/")) != named(in("D:/engine/") + "float c;\n") && named(in("D:/engine/")) != named("float a;\n"));
    }
    CHECK(!Cache::Read(file, bytes));
    { fs::create_directories(root); std::ofstream(file, std::ios::binary) << "not a shader"; }
    CHECK(!Cache::Read(file, bytes));
    Cache::Forget(file);
    CHECK(!fs::exists(file));

    Microsoft::WRL::ComPtr<ID3D11Device> device;
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)))
        std::printf("no software device: the second half is skipped\n");
    else
    {
        const auto compile = [&](const std::string& define, const std::string& source = "float4 main() : SV_Target { return SHADE; }")
        {
            RHI::ShaderDesc desc;
            desc.stage = RHI::ShaderStage::Pixel;
            desc.sourceCode = "#define SHADE " + define + "\n" + source;
            desc.entryPoint = "main";
            desc.debugName = "test";
            const RHI::D3D11Shader shader(device.Get(), desc);
        };
        Cache::ResetStats();
        compile("0.5");
        CHECK(Cache::GetStats().compiled == 1 && Cache::GetStats().read == 0);
        compile("0.5");
        CHECK(Cache::GetStats().compiled == 1 && Cache::GetStats().read == 1);
        compile("0.25");                                                    // a define that is used: another shader
        CHECK(Cache::GetStats().compiled == 2);
        // damaged: half of it, then garbage of the right length
        for (int kind = 0; kind < 2; ++kind)
        {
            for (const auto& e : fs::directory_iterator(root))
            {
                const uintmax_t size = fs::file_size(e.path());
                if (kind == 0) fs::resize_file(e.path(), size / 2);
                else { std::fstream f(e.path(), std::ios::binary | std::ios::in | std::ios::out); f.seekp(static_cast<std::streamoff>(size / 2)); f << "garbage in the middle of it"; }
            }
            const uint32_t before = Cache::GetStats().compiled;
            compile("0.5");
            CHECK(Cache::GetStats().compiled == before + 1);                // made again ...
            compile("0.5");
            CHECK(Cache::GetStats().compiled == before + 1);                // ... and good again
        }
        bool threw = false;
        try { compile("nonsense here"); } catch (const std::exception&) { threw = true; }
        CHECK(threw);
    }

    Cache::SetDirectory("");
    fs::remove_all(root, ec);
    if (g_failures) { std::printf("%d check(s) failed\n", g_failures); return 1; }
    std::printf("shader_bytecode_cache_tests: all passed\n");
    return 0;
}
