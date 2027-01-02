#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
	using Microsoft::WRL::ComPtr;

	class D3D11Shader: public IShader, public D3D11Object
	{
    public:
		D3D11Shader(ID3D11Device* device, const ShaderDesc& desc);
		~D3D11Shader() override = default;

        // IGraphicsResource
        const std::string& GetDebugName() const override { return m_DebugName; }
        void SetDebugName(const std::string& name) override { m_DebugName = name; }
        bool IsValid() const override { return m_Bytecode != nullptr; }      // (without its object only while the device is lost)

        // D3D11Object
        void Drop() override { m_ShaderObject.Reset(); }
        bool Make(ID3D11Device* device) override { return SUCCEEDED(CreateObject(device, m_Stage)); }

        //IShader
        bool IsCompiled() const override { return m_Bytecode != nullptr; }

        // D3D11-specific
        ID3D11DeviceChild* GetD3D11Shader() const { return m_ShaderObject.Get(); }
        ID3DBlob* GetBlob() const { return m_Bytecode.Get(); }

    private:
        ComPtr<ID3D11DeviceChild> m_ShaderObject; 
        ComPtr<ID3DBlob> m_Bytecode;
        ShaderStage m_Stage;
        std::string m_DebugName;

        bool CompileFromSource(ID3D11Device* device, const ShaderDesc& desc);
        HRESULT CreateObject(ID3D11Device* device, ShaderStage stage);      // m_Bytecode -> m_ShaderObject
	};
}
