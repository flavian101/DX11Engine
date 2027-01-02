#include "dxpch.h"
#include "core/Log.h"
#include "D3D11Shader.h"
#include "ShaderBytecodeCache.h"
#include <d3dcompiler.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>


namespace DXEngine::RHI
{
	static const char* GetShaderProfile(ShaderStage stage)
	{
		return stage == ShaderStage::Vertex ? "vs_5_0" : "ps_5_0";
	}

	D3D11Shader::D3D11Shader(ID3D11Device* device, const ShaderDesc& desc)
		:m_Stage(desc.stage), m_DebugName(desc.debugName)
	{
		if (!CompileFromSource(device, desc))
		{
			throw std::runtime_error("Failed to compile shader: " + desc.debugName);
		}
	}

    bool D3D11Shader::CompileFromSource(ID3D11Device* device, const ShaderDesc& desc) {
        // Setup D3D11 compilation flags
        DWORD flags = D3DCOMPILE_ENABLE_STRICTNESS;

        if (desc.enableDebug) {
            flags |= D3DCOMPILE_DEBUG;
            flags |= D3DCOMPILE_SKIP_OPTIMIZATION;
        }
        else {
            switch (desc.optimizationLevel) {
            case OptimizationLevel::None:
                flags |= D3DCOMPILE_SKIP_OPTIMIZATION;
                break;
            case OptimizationLevel::Level1:
                flags |= D3DCOMPILE_OPTIMIZATION_LEVEL1;
                break;
            case OptimizationLevel::Level3:
                flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
                break;
            }
        }

        // Compiled before? The preprocessor (fast) puts every include and define into one text, and that names the file.
        std::string cached;
        if (!ShaderBytecodeCache::Directory().empty())
        {
            ComPtr<ID3DBlob> text, ignored;
            if (SUCCEEDED(D3DPreprocess(desc.sourceCode.c_str(), desc.sourceCode.length(), desc.debugName.c_str(), nullptr,
                                        D3D_COMPILE_STANDARD_FILE_INCLUDE, text.GetAddressOf(), ignored.GetAddressOf())))
                cached = ShaderBytecodeCache::FileFor(text->GetBufferPointer(), text->GetBufferSize(), desc.entryPoint, GetShaderProfile(desc.stage), flags);
        }
        const auto kept = [&]
        {
            std::vector<uint8_t> bytes;
            if (!ShaderBytecodeCache::Read(cached, bytes)) return false;
            if (SUCCEEDED(D3DCreateBlob(bytes.size(), m_Bytecode.ReleaseAndGetAddressOf())))
            {
                std::memcpy(m_Bytecode->GetBufferPointer(), bytes.data(), bytes.size());
                if (SUCCEEDED(CreateObject(device, desc.stage)) || Gone(device))
                    return true;
                ShaderBytecodeCache::Forget(cached);             // the device does not take it (a damaged file): compiled like a new one
                m_Bytecode.Reset();
            }
            return false;
        };
        if (kept()) return true;
        const ShaderBytecodeCache::Compiling alone(cached);      // (another thread may be at the very same one)
        if (alone.Waited() && kept()) return true;

        ShaderBytecodeCache::CountCompile();
        ComPtr<ID3DBlob> errorBlob;
        const auto started = std::chrono::steady_clock::now();
        HRESULT hr = D3DCompile(
            desc.sourceCode.c_str(),
            desc.sourceCode.length(),
            desc.debugName.c_str(),
            nullptr, // Defines
            D3D_COMPILE_STANDARD_FILE_INCLUDE,
            desc.entryPoint.c_str(),
            GetShaderProfile(desc.stage),
            flags, 0,
            m_Bytecode.GetAddressOf(),
            errorBlob.GetAddressOf()
        );

        if (const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count(); took > 1.0)
        {
            char text[32];
            std::snprintf(text, sizeof text, "%.1f s", took);
            Log::Info("Shader", "compiling " + desc.debugName + " (" + GetShaderProfile(desc.stage) + ") took " + text + "; it is kept for next time");
        }

        if (FAILED(hr)) {
            if (errorBlob) {
                // a caller that takes the message (ShaderCache) reports it with the file's name: here it is only detail
                Log::Write(desc.errorOutput ? LogLevel::Trace : LogLevel::Error, "Shader", static_cast<const char*>(errorBlob->GetBufferPointer()));
                if (desc.errorOutput)
                    desc.errorOutput->assign(static_cast<const char*>(errorBlob->GetBufferPointer()), errorBlob->GetBufferSize());
            }
            else if (desc.errorOutput) {
                *desc.errorOutput = "the shader could not be compiled (HRESULT " + std::to_string(static_cast<unsigned long>(hr)) + ")";
            }
            return false;
        }

        hr = CreateObject(device, desc.stage);
        if (FAILED(hr) && !Gone(device))
            return false;

        ShaderBytecodeCache::Write(cached, m_Bytecode->GetBufferPointer(), m_Bytecode->GetBufferSize());
        return true;
    }

    HRESULT D3D11Shader::CreateObject(ID3D11Device* device, ShaderStage stage)
    {
        HRESULT hr;
        if (stage == ShaderStage::Vertex)
        {
            ComPtr<ID3D11VertexShader> vs;
            hr = device->CreateVertexShader(m_Bytecode->GetBufferPointer(), m_Bytecode->GetBufferSize(), nullptr, &vs);
            if (SUCCEEDED(hr)) m_ShaderObject = vs;
        }
        else
        {
            ComPtr<ID3D11PixelShader> ps;
            hr = device->CreatePixelShader(m_Bytecode->GetBufferPointer(), m_Bytecode->GetBufferSize(), nullptr, &ps);
            if (SUCCEEDED(hr)) m_ShaderObject = ps;
        }
        return hr;
    }
}
