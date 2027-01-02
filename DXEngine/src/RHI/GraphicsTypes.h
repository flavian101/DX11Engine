#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace DXEngine::RHI
{
    // ============================================================================
    // What is here, something draws with: a format, a stage or a state is added together with what needs it.
    // ============================================================================

    enum class TextureFormat {
        RGBA8_UNORM,
        RGBA8_SRGB,           // sRGB color space
        RGBA16_FLOAT,
        RGBA32_FLOAT,
        R8_UNORM,
        R16_FLOAT,
        RG16_FLOAT,
        R32_FLOAT,
        RG32_FLOAT,
        R11G11B10_FLOAT,      // HDR format
        BC7_UNORM,            // High quality compressed
        BC7_SRGB,             // BC7 holding colours: the GPU converts to linear when it samples
        D24_UNORM_S8_UINT,
        D32_FLOAT             // High precision depth
    };

    enum class ShaderStage {
        Vertex,
        Pixel
    };

    // ============================================================================
    // Vertex Attributes
    // ============================================================================

    // VertexAttributeType, DataFormat and PrimitiveTopology are written as numbers into the files of loaded models (ModelCache): new ones go at
    // the end, and one that nothing uses stays.

    enum class VertexAttributeType
    {
        Position,
        Normal,
        Tangent,
        Bitangent,
        TexCoord0,
        TexCoord1,
        TexCoord2,
        TexCoord3,
        Color0,
        Color1,
        BlendIndices,
        BlendWeights,
        Custom
    };

    enum class DataFormat
    {
        Float,
        Float2,
        Float3,
        Float4,
        Int,
        Int2,
        Int3,
        Int4,
        UInt,     
        UInt2,    
        UInt3,    
        UInt4,    
        UByte4,
        UByte4N,
        Short2,
        Short2N,
        Short4,
        Short4N,
        Half2,
        Half4
    };

    struct VertexAttribute
    {
        VertexAttributeType Type;
        DataFormat Format;
        std::string SemanticName;
        uint32_t SemanticIndex;
        uint32_t Offset;
        uint32_t Slot;
        bool PerInstance;

        VertexAttribute() = default;
        VertexAttribute(VertexAttributeType attrType,
            DataFormat dataFormat,
            const std::string& semantic = "",
            uint32_t semIndex = 0,
            uint32_t inputSlot = 0,
            bool instanceData = false)
            : Type(attrType)
            , Format(dataFormat)
            , SemanticName(semantic.empty() ? GetDefaultSemanticName(attrType) : semantic)
            , SemanticIndex(semIndex)
            , Offset(0) // Will be calculated by layout
            , Slot(inputSlot)
            , PerInstance(instanceData)
        {
        }

        uint32_t GetSize() const
        {
            switch (Format)
            {
            case DataFormat::Float:     return sizeof(float);
            case DataFormat::Float2:    return sizeof(float) * 2;
            case DataFormat::Float3:    return sizeof(float) * 3;
            case DataFormat::Float4:    return sizeof(float) * 4;
            case DataFormat::Int:       return sizeof(int32_t);
            case DataFormat::Int2:      return sizeof(int32_t) * 2;
            case DataFormat::Int3:      return sizeof(int32_t) * 3;
            case DataFormat::Int4:      return sizeof(int32_t) * 4;
            case DataFormat::UInt:      return sizeof(uint32_t);
            case DataFormat::UInt2:     return sizeof(uint32_t) * 2;
            case DataFormat::UInt3:     return sizeof(uint32_t) * 3;
            case DataFormat::UInt4:     return sizeof(uint32_t) * 4;
            case DataFormat::UByte4:    return sizeof(uint8_t) * 4;
            case DataFormat::UByte4N:   return sizeof(uint8_t) * 4;
            case DataFormat::Short2:    return sizeof(int16_t) * 2;
            case DataFormat::Short2N:   return sizeof(int16_t) * 2;
            case DataFormat::Short4:    return sizeof(int16_t) * 4;
            case DataFormat::Short4N:   return sizeof(int16_t) * 4;
            case DataFormat::Half2:     return sizeof(uint16_t) * 2;
            case DataFormat::Half4:     return sizeof(uint16_t) * 4;
            default:                    return 0;
            }
        }

        static std::string GetDefaultSemanticName(VertexAttributeType type)
        {
            switch (type)
            {
            case VertexAttributeType::Position:     return "POSITION";
            case VertexAttributeType::Normal:       return "NORMAL";
            case VertexAttributeType::Tangent:      return "TANGENT";
            case VertexAttributeType::Bitangent:    return "BITANGENT";
            case VertexAttributeType::TexCoord0:    return "TEXCOORD";
            case VertexAttributeType::TexCoord1:    return "TEXCOORD";
            case VertexAttributeType::TexCoord2:    return "TEXCOORD";
            case VertexAttributeType::TexCoord3:    return "TEXCOORD";
            case VertexAttributeType::Color0:       return "COLOR";
            case VertexAttributeType::Color1:       return "COLOR";
            case VertexAttributeType::BlendIndices: return "BLENDINDICES";
            case VertexAttributeType::BlendWeights: return "BLENDWEIGHT";
            case VertexAttributeType::Custom:       return "CUSTOM";
            default:                                return "UNKNOWN";
            }
        }
    };


    enum class PrimitiveTopology {
        TriangleList,
        TriangleStrip,
        LineList,
        LineStrip,
        PointList,
        TriangleListAdj,
        TriangleStripAdj,
        LineListAdj,
        LineStripAdj,
        PatchList      //: For tessellation
    };

    enum class BlendMode {
        Opaque,
        AlphaBlend,
        Additive,
        Multiply,
        Premultiplied, //Premultiplied alpha
        PremultipliedFresh, // Premultiplied, and the picture's alpha goes below 0 where the surface covers it: falling water, for the temporal anti-aliasing
        PremultipliedPassing, // Premultiplied, and the picture's alpha goes above 1 where the surface covers it, as Additive's does: sparks and smoke
        AdditiveByAlpha // Additive, by as much as alpha says: an additive surface that fades (Material::GetDrawnState). No material says it itself
    };

    enum class DepthTestMode {
        None,
        Less,
        LessEqual,
        Greater,
        GreaterEqual,  
        Equal,
        NotEqual,      
        Always         
    };

    enum class CullMode {
        None,
        Front,
        Back
    };

    struct RasterizerState
    {
        CullMode cullMode = CullMode::Back;
        bool wireframe = false;
        int32_t depthBias = 0;
        float slopeScaledDepthBias = 0.0f;
        bool scissorEnable = false;
    };

    // ============================================================================
    // Devices and buffers
    // ============================================================================

    enum class GraphicsAPI
    {
        DirectX11
    };

    enum class BufferType
    {
        Vertex,
        Index,
        Uniform,
        Storage
    };

    enum class BufferUsage
    {
        Static,
        Dynamic
    };

    // ============================================================================
    //: Sampler States
    // ============================================================================

    enum class FilterMode
    {
        Point,
        Linear,
        Anisotropic
    };

    enum class AddressMode
    {
        Wrap,
        Clamp
    };

    struct SamplerDesc
    {
        FilterMode minFilter = FilterMode::Linear;
        FilterMode magFilter = FilterMode::Linear;
        FilterMode mipFilter = FilterMode::Linear;

        AddressMode addressU = AddressMode::Wrap;
        AddressMode addressV = AddressMode::Wrap;
        AddressMode addressW = AddressMode::Wrap;

        float mipLODBias = 0.0f;
        uint32_t maxAnisotropy = 16;

        bool comparison = false;     // for SampleCmp, as shadow maps need it: 1 where the reference is at most what the texture says

        std::string debugName;
    };

    // ============================================================================
    // Pipeline Description
    // ============================================================================

    struct PipelineDesc
    {
        // Shader Stages
        class IShader* vertexShader = nullptr;
        class IShader* pixelShader = nullptr;

        // Input Layout
        std::vector<VertexAttribute> inputLayout;

        // Rasterizer State
        RasterizerState rasterizer;

        // Depth-stencil state
        DepthTestMode depthTest = DepthTestMode::Less;
        bool depthWrite = true;

        // Blend state
        BlendMode blendMode = BlendMode::Opaque;          // of every render target

        // Topology
        PrimitiveTopology topology = PrimitiveTopology::TriangleList;

        std::string debugName;
    };

    // ============================================================================
    //: Query Objects (for GPU profiling)
    // ============================================================================

    struct QueryDesc
    {
        uint32_t count = 1;          // timestamps
        std::string debugName;
    };

    // ============================================================================
    // Texture Description
    // ============================================================================


    enum class TextureType {
        Texture2D,
        Texture3D,
        TextureCube,
        Texture2DArray
    };

    // What the alpha of a colour picture says. It comes from looking at its pixels (ImageMips::AlphaOf), not from the device.
    enum class TextureAlpha : uint8_t {
        Unknown,        // nobody looked
        Opaque,         // solid everywhere
        Cutout,         // solid or not there, but for the edges: a leaf, a fence
        Soft            // parts are half see-through: glass, smoke, hair
    };

    struct TextureDesc {
        TextureType type = TextureType::Texture2D;
        TextureFormat format = TextureFormat::RGBA8_UNORM;
        uint32_t width = 0;
        uint32_t height = 0;
        uint32_t depth = 1;
        uint32_t mipLevels = 1;
        uint32_t arraySize = 1;

        bool isRenderTarget = false;
        bool isDepthStencil = false;
        bool generateMips = false;          //Auto-generate mipmaps

        const void* initialData = nullptr;
        std::string debugName;

        // When the graphics card is reset (IGraphicsDevice::Renew) everything on it is gone. Normally a copy of what the CPU put into a texture
        // is kept, and put back. True: no copy; whoever made this asks ContentsLost() and makes it again. For what is large and can be had again.
        bool makerRefills = false;

        // A 2D texture that is only the end of a larger picture's chain of levels, without the first 'firstLevel' ones: the sizes above are
        // those of what is there, these the whole picture's, which is what the texture says it has (ITexture::GetFirstLevel).
        uint32_t firstLevel = 0;
        uint32_t wholeWidth = 0;
        uint32_t wholeHeight = 0;
    };

    // ============================================================================
    // Shader Description
    // ============================================================================


    enum class OptimizationLevel {
        None,
        Level1,
        Level3
    };

    struct ShaderDesc {
        ShaderStage stage;
        std::string sourceCode;
        std::string entryPoint = "main";
        std::string debugName;

        bool enableDebug = false;
        OptimizationLevel optimizationLevel = OptimizationLevel::Level1;

        // Optional: when set, the compiler's message (file(line,column): error ...) is written here if compilation fails.
        // The pointer only has to stay valid for the CreateShader call.
        std::string* errorOutput = nullptr;
    };

    // ============================================================================
    // Buffer Description
    // ============================================================================

    // ----------------------------------------------------------------------------
    // BufferDesc
    //
    //  type     what the buffer is bound as.
    //             Uniform  constant buffer (size is rounded up to 16 bytes).
    //             Storage  STRUCTURED buffer read in shaders through a shader resource view (StructuredBuffer<T>,
    //                      bound with ICommandBuffer::SetBuffer). 'stride' is sizeof(T) and is required.
    //  usage    Static   written once at creation (needs initialData), never changes.
    //           Dynamic  rewritten by the CPU, typically every frame (Update).
    //
    //  A Dynamic Update() REPLACES the contents of the whole buffer: bytes outside the written range are
    //  undefined afterwards. Always write the complete live range.
    //
    //  Use ValidateBufferDesc() to check a description before creating the buffer.
    // ----------------------------------------------------------------------------
    struct BufferDesc {
        BufferType type = BufferType::Vertex;
        BufferUsage usage = BufferUsage::Static;
        uint32_t size = 0;
        uint32_t stride = 0;

        bool makerRefills = false;          // see TextureDesc::makerRefills. Kept is what a buffer was made with, and all constants.

        const void* initialData = nullptr;
        std::string debugName;
    };

    // Largest element a structured buffer can hold (a D3D11 limit; the other APIs allow at least as much).
    constexpr uint32_t kMaxStructuredStride = 2048;

    // Checks a BufferDesc against the rules every backend shares. Returns an empty string when the description
    // is valid, otherwise a sentence saying what is wrong (suitable for a log or an exception message).
    // Pure logic: no device needed, so it is unit-tested.
    inline std::string ValidateBufferDesc(const BufferDesc& d)
    {
        const std::string name = d.debugName.empty() ? std::string("buffer") : "buffer '" + d.debugName + "'";

        if (d.size == 0)
            return name + ": size is 0";

        if (d.type == BufferType::Storage)
        {
            if (d.stride == 0)
                return name + ": a Storage buffer needs a stride (the element size)";
            if (d.stride % 4 != 0)
                return name + ": the stride of a Storage buffer must be a multiple of 4 bytes";
            if (d.stride > kMaxStructuredStride)
                return name + ": the stride of a Storage buffer is limited to " + std::to_string(kMaxStructuredStride) + " bytes";
            if (d.size % d.stride != 0)
                return name + ": size must be a whole number of elements (size % stride != 0)";
        }

        // A Static buffer is filled once at creation.
        if (d.usage == BufferUsage::Static && d.initialData == nullptr)
            return name + ": a Static buffer needs initialData (it cannot be written after creation)";

        return {};
    }

    // ============================================================================
    // Other Existing Types
    // ============================================================================


    struct ViewportDesc {
        float x = 0.0f;
        float y = 0.0f;
        float width = 0.0f;
        float height = 0.0f;
        float minDepth = 0.0f;
        float maxDepth = 1.0f;
    };

    struct DeviceCapability {
        uint32_t maxTextureSize = 0;
        std::string deviceName;
    };
}
