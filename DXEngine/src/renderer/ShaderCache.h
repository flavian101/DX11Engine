#pragma once
#include "RHI/GraphicsDevice.h"
#include "utils/Mesh/Utils/VertexAttribute.h"
#include "utils/material/Material.h"
#include "shaders/ShaderProgram.h"
#include <memory>
#include <unordered_map>
#include <string>
#include <mutex>
#include <vector>

namespace DXEngine {

    // ========== SHADER FEATURE FLAGS ==========
    // What a shader variant is compiled WITH, besides the textures. (Which textures a material has is not a feature
    // flag: it is the material's texture mask, one bit per TextureSlot, described by MaterialSlots.h.)
    namespace ShaderFeature {
        constexpr uint32_t None = 0;

        // Vertex attributes the mesh provides
        constexpr uint32_t HasNormals = 1 << 0;
        constexpr uint32_t HasTangents = 1 << 1;
        constexpr uint32_t HasTexCoords = 1 << 2;
        constexpr uint32_t HasSecondTexCoords = 1 << 3;
        constexpr uint32_t HasVertexColors = 1 << 4;
        constexpr uint32_t HasSkinning = 1 << 5;

        // Rendering features
        constexpr uint32_t AlphaTest = 1 << 6;
        constexpr uint32_t Lighting = 1 << 7;
        constexpr uint32_t Shadows = 1 << 8;
        constexpr uint32_t Blended = 1 << 9;     // the surface is alpha blended: only pixels that would be invisible are discarded
    }

    // ========== SHADER VARIANT KEY ==========
    // Four integers, so building one, comparing two and hashing one cost nothing and allocate nothing: the lookup runs for EVERY
    // draw (the depth pre-pass and the forward pass each ask for their shader per draw). It used to hold two strings (the shading
    // model's name and a string built from the vertex layout) and a copy of the whole VertexLayout.
    // The layout itself is only needed to COMPILE a variant, so it is passed to GetShaderVariant beside the key, not inside it.
    struct ShaderVariantKey {
        ShadingModel model = ShadingModel::Lit;
        uint32_t featureFlags = 0;      // Combination of ShaderFeature flags
        uint32_t textureMask = 0;       // Material::GetTextureMask(): bit i = a texture in TextureSlot i
        uint64_t layoutHash = 0;        // VertexLayout::GetHash()

        bool operator==(const ShaderVariantKey& other) const {
            return model == other.model &&
                featureFlags == other.featureFlags &&
                textureMask == other.textureMask &&
                layoutHash == other.layoutHash;
        }

        std::string ToString() const;   // for the log: "Lit_<flags>_t<mask>_<layout hash in hex>"
    };

    struct ShaderVariantKeyHash {
        size_t operator()(const ShaderVariantKey& key) const {
            // splitmix64 steps over the four integers: every bit of every field reaches every bit of the result
            auto mix = [](uint64_t x) {
                x += 0x9E3779B97F4A7C15ull;
                x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
                x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
                return x ^ (x >> 31);
            };
            uint64_t h = mix(static_cast<uint64_t>(key.model));
            h = mix(h ^ key.featureFlags);
            h = mix(h ^ (static_cast<uint64_t>(key.textureMask) << 1));
            h = mix(h ^ key.layoutHash);
            return static_cast<size_t>(h);
        }
    };

    // ========== SHADER CACHE CONFIGURATION ==========
    struct ShaderCacheConfig {
        std::string shaderDirectory = "assets/shaders/";
        bool enableHotReload = false;
        bool enableDebugInfo = false;
        bool enableOptimization = true;
        bool precompileCommonVariants = true;
        size_t maxCachedVariants = 256;

        // Fallback shaders
        std::string fallbackVertexShader = "Standard.vs.hlsl";
        std::string fallbackPixelShader = "Lit.ps.hlsl";
    };

    // ========== SHADER CACHE STATISTICS ==========
    struct ShaderCacheStats {
        size_t totalVariants = 0;
        size_t cacheHits = 0;
        size_t cacheMisses = 0;
        size_t compilationFailures = 0;
        size_t hotReloads = 0;

        void Reset() {
            totalVariants = cacheHits = cacheMisses = 0;
            compilationFailures = hotReloads = 0;
        }

        float GetHitRate() const {
            size_t total = cacheHits + cacheMisses;
            return total > 0 ? (static_cast<float>(cacheHits) / total) * 100.0f : 0.0f;
        }

        std::string ToString() const;
    };

    
    class ShaderCache {
    public:
        explicit ShaderCache(std::shared_ptr<RHI::IGraphicsDevice> device);
        ~ShaderCache();

        // Initialization
        bool Initialize(const ShaderCacheConfig& config = {});
        void Shutdown();
        void Update(); // For hot reload checking

        // Main Interface - Get shader for mesh/material combination
        std::shared_ptr<ShaderProgram> GetShaderForMaterial(
            const VertexLayout& layout,
            const Material* material
        );

        // Direct variant access
        // 'layout' is what the key's layoutHash was made from: it is only read when the variant has to be compiled.
        std::shared_ptr<ShaderProgram> GetShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout);
        std::shared_ptr<ShaderProgram> GetFallbackShader(ShadingModel model);

        // The depth-only vertex shader the shadow pass draws casters with (ShadowCaster.vs.hlsl). Two variants only:
        // static and skinned (decided by the mesh's vertex layout), because a depth pass needs nothing but the position.
        // Returns nullptr when the shader cannot be compiled.
        std::shared_ptr<ShaderProgram> GetShadowCasterShader(const VertexLayout& layout);

        // Base shader loading (without variants)
        bool LoadBaseShader(const std::string& name,
            const std::string& vsPath,
            const std::string& psPath);
        std::shared_ptr<ShaderProgram> GetBaseShader(const std::string& name);

        // Precompilation
        void PrecompileCommonVariants();
        void PrecompileVariantForMaterial(ShadingModel model);

        // Cache Management
        void ClearCache();
        void PruneUnusedVariants();

        // Hot Reload
        void EnableHotReload(bool enable);
        void ReloadShader(const std::string& shaderPath);
        void ReloadAllShaders();

        // Feature Analysis
        uint32_t AnalyzeVertexLayout(const VertexLayout& layout);
        // blended: the material's RenderState alpha-blends (it needs the Blended feature, whatever the shading model)
        uint32_t CombineFeatures(uint32_t layoutFeatures, ShadingModel model, bool blended);

        // Statistics
        const ShaderCacheStats& GetStats() const { return m_Stats; }
        void ResetStats() { m_Stats.Reset(); }
        std::string GetDebugInfo() const;

        // Configuration
        void SetConfig(const ShaderCacheConfig& config) { m_Config = config; }
        const ShaderCacheConfig& GetConfig() const { return m_Config; }

    private:
        // Shader Entry for base shaders
        struct ShaderEntry {
            std::shared_ptr<ShaderProgram> program;
            std::string vsPath;
            std::string psPath;
            uint64_t lastModified = 0;
        };

        // Variant Entry with usage tracking
        struct VariantEntry {
            std::shared_ptr<ShaderProgram> program;
            size_t lastUsedFrame = 0;
            std::string vsPath;
            std::string psPath;
        };

        // Core Compilation
        std::shared_ptr<ShaderProgram> CreateShaderVariant(
            const ShaderVariantKey& key, const VertexLayout& layout);

        std::shared_ptr<RHI::IShader> CompileShaderFromFile(
            const std::string& path,
            RHI::ShaderStage stage,
            const std::string& defines = ""
        );

        // Shader Path Resolution
        std::pair<std::string, std::string> GetShaderPaths(ShadingModel model);   // from the ShadingModels table

        // Define String Generation
        // "#define ..." lines: the texture ones come from the slot table (MaterialSlots::GenerateTextureDefines)
        std::string GenerateDefinesString(uint32_t features, uint32_t textureMask, const VertexLayout& layout);

        // Hot Reload Support
        void CheckForFileChanges();
        void UpdateFileTimestamp(const std::string& filePath);
        bool HasFileChanged(const std::string& filePath);
        uint64_t GetFileModificationTime(const std::string& path);

        // Utility
        std::string LoadShaderSource(const std::string& path);
        void LogError(const std::string& message);
        void LogWarning(const std::string& message);
        void LogInfo(const std::string& message);

    private:
        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        ShaderCacheConfig m_Config;
        ShaderCacheStats m_Stats;

        // Cache Storage
        std::unordered_map<std::string, ShaderEntry> m_BaseShaders;
        std::unordered_map<ShaderVariantKey, VariantEntry, ShaderVariantKeyHash> m_VariantCache;
        std::unordered_map<ShadingModel, std::shared_ptr<ShaderProgram>> m_FallbackShaders;
        std::shared_ptr<ShaderProgram> m_ShadowCasterPrograms[2];   // [0] static, [1] skinned

        // Hot Reload Tracking
        std::unordered_map<std::string, uint64_t> m_FileTimestamps;

        // Usage Tracking
        size_t m_CurrentFrame = 0;

        // Thread Safety
        mutable std::mutex m_CacheMutex;

        bool m_Initialized = false;
    };

    // UTILITY FUNCTIONS 
    namespace ShaderUtils {
        // Feature flag helpers
        bool HasFeature(uint32_t flags, uint32_t feature);
        void SetFeature(uint32_t& flags, uint32_t feature, bool enabled);
        std::string FeaturesToString(uint32_t flags);
    }
}