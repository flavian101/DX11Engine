#pragma once
#include "RHI/GraphicsDevice.h"
#include "resources/mesh/VertexAttribute.h"
#include "resources/material/Material.h"
#include "resources/shader/ShaderProgram.h"
#include "resources/material/graph/MaterialGraph.h"
#include <atomic>
#include <functional>
#include <set>
#include <memory>
#include <unordered_map>
#include <string>
#include <utility>
#include <mutex>
#include <vector>

namespace DXEngine {

    class MaterialGraphAsset;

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
        // The GPU terrain's patch (VertexLayout::IsTerrainPatch): drawn with TerrainPatch.vs.hlsl, which makes the normal, tangent and texture
        // coordinate from the height image, so the pixel shader gets them as if the mesh had them (HasNormals | HasTangents | HasTexCoords).
        constexpr uint32_t TerrainPatch = 1 << 10;
        constexpr uint32_t TerrainCliff = 1 << 27;     // the rock of its cliffs (VertexLayout::IsTerrainCliff): TerrainCliff.vs.hlsl, with TerrainPatch

        // Asked for by the PASS, not by the material (GetShaderForMaterial's 'passFeatures')
        constexpr uint32_t AmbientTarget = 1 << 11;    // a second render target is bound, for the light from all around (SceneOutput::ambient)
        constexpr uint32_t Glass = 1 << 13;            // light goes through it (Material::IsGlass)
        constexpr uint32_t WaterRipples = 1 << 14;     // water with rings on it (DrawItem::ripples)
        constexpr uint32_t WaterWaves = 1 << 15;       // water with waves that have a height (DrawItem::waves): WaterWaves.vs.hlsl moves its points
        constexpr uint32_t SolidPart = 1 << 12;        // only the pixels of a blended surface that are solid (Material::HasSolidPart)
        // Something that fades away (RenderState::fades)
        constexpr uint32_t Fades = 1 << 16;            // blended, and seen down to the last trace of it
        constexpr uint32_t FadesWhole = 1 << 17;       // a solid or additive one: only the material's own alpha counts, as no other did while it was 1
        constexpr uint32_t FadesCutout = 1 << 18;      // a cut-out: the same, where it is not a hole
        // Things far away that are drawn as pictures of themselves (renderer/Impostors)
        constexpr uint32_t Impostor = 1 << 24;         // the picture: Impostor.vs/.ps.hlsl, in place of the shading model's
        constexpr uint32_t ImpostorBake = 1 << 25;     // taking it: the material as ImpostorBake.ps.hlsl writes it down, unlit
        constexpr uint32_t GivesWay = 1 << 26;         // a mesh that hands over to its picture, pixel by pixel (DrawItem::givesWay)
    }

    // ========== SHADER VARIANT KEY ==========
    // Four integers, so building one, comparing two and hashing one cost nothing and allocate nothing: the lookup runs for EVERY
    // draw (the depth pre-pass and the forward pass each ask for their shader per draw). It used to hold two strings (the shading
    // model's name and a string built from the vertex layout) and a copy of the whole VertexLayout.
    // The layout itself is only needed to COMPILE a variant, so it is passed to GetShaderVariant beside the key, not inside it.
    struct ShaderVariantKey {
        ShadingModel model = ShadingModel::Lit;
        uint32_t featureFlags = 0;      // Combination of ShaderFeature flags
        uint64_t textureMask = 0;       // Material::GetTextureMask(): bit i = a texture in TextureSlot i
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
            h = mix(h ^ (key.textureMask << 1 | key.textureMask >> 63));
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
        bool precompileCommonVariants = false; // nine variants without any texture, whether a scene uses them or not: a start does not wait for them
        size_t maxCachedVariants = 256;
        size_t hotReloadCheckFrames = 30;      // with hot reload on: look at the files' modification times every this many Update() calls
        bool compileGraphsAside = false;       // the shaders of material graphs (ShaderCacheGraphs.cpp): on a worker, with what was there before drawn until they
                                               // are ready. For an editor; a game makes them while it loads, like all others

        // Fallback shaders
        std::string fallbackVertexShader = "Standard.vs.hlsl";
        std::string fallbackPixelShader = "Lit.ps.hlsl";
    };

    // ========== COMPILE ERRORS ==========
    // A shader that does not compile used to leave a line in the debugger output and an object that silently did not draw. Now every
    // failed compile is kept with the compiler's message until the same shader (with the same defines) compiles again, and an optional
    // handler hears about each one when it happens.
    struct ShaderCompileError {
        std::string file;       // the shader file that was being compiled, e.g. "assets/shaders/Lit.ps.hlsl"
        std::string message;    // what the compiler said (file(line,column): error X...), or why nothing was compiled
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
        // Once per frame (the Renderer does it): counts frames, and with hot reload on, every hotReloadCheckFrames frames looks for
        // shader files that changed (a variant's own files and everything they #include) and rebuilds the variants made from them.
        void Update();

        // Main Interface - Get shader for mesh/material combination
        std::shared_ptr<ShaderProgram> GetShaderForMaterial(
            const VertexLayout& layout,
            const Material* material,
            uint32_t passFeatures = 0           // ShaderFeature::AmbientTarget, SolidPart, WaterRipples
        );

        // Direct variant access
        // 'layout' is what the key's layoutHash was made from: it is only read when the variant has to be compiled.
        std::shared_ptr<ShaderProgram> GetShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout);
        std::shared_ptr<ShaderProgram> GetFallbackShader(ShadingModel model);

        // The depth-only program the shadow pass draws casters with (ShadowCaster.vs.hlsl). Two variants for solid casters:
        // static and skinned (decided by the mesh's vertex layout), because a depth pass needs nothing but the position.
        //
        // `cutout` is the caster's material when it is a CUT-OUT (RenderState::alphaTest; null for everything else): the program
        // then also has a pixel shader (ShadowCaster.ps.hlsl) that discards the holes of the material's picture, so a leaf card
        // casts the shadow of its leaf. Only the two slots that decide alpha split the variants (diffuse texture, opacity map),
        // and only when the mesh has UVs to read them with: a cut-out without pictures is one variant per layout kind.
        // Returns nullptr when the shader cannot be compiled.
        std::shared_ptr<ShaderProgram> GetShadowCasterShader(const VertexLayout& layout, const Material* cutout = nullptr);

        // Which of the kShadowCasterVariants programs this is. Pure (tested). Solid: 0 static, 1 skinned. Cut-out:
        // 2 + skinned + 2 * pictures, pictures = 1 (diffuse texture) | 2 (opacity map), 0 when the mesh has no UV.
        static constexpr size_t kShadowCasterVariants = 10;
        static size_t ShadowCasterVariant(bool skinned, bool cutout, bool hasTexCoords, uint64_t textureMask);
        // The GPU terrain's patch casts through TerrainPatch.vs.hlsl (depth only), and a terrain with holes adds ShadowCaster.ps.hlsl to
        // leave them out ('cutout' is then its material: ShadowCaster::CutoutMaterial). Two more programs, kept after the ten.
        static constexpr size_t kTerrainPatchCaster = kShadowCasterVariants;
        static constexpr size_t kTerrainPatchHoleCaster = kShadowCasterVariants + 1;
        // MotionPass's programs (GetMotionShader): the ten variants once more, with MOTION_VECTORS and always a pixel shader.
        static constexpr size_t kFirstMotionProgram = kShadowCasterVariants + 2;
        static constexpr size_t kShadowCasterPrograms = kFirstMotionProgram + kShadowCasterVariants;
        // The program that draws how far an object moved on the screen (ShadowCaster.vs / .ps.hlsl); 'cutout': as GetShadowCasterShader.
        std::shared_ptr<ShaderProgram> GetMotionShader(const VertexLayout& layout, const Material* cutout = nullptr);

        // A fullscreen post-process program: Fullscreen.vs.hlsl (one triangle made from the vertex index, no vertex buffer) plus the
        // given pixel shader file (e.g. "Tonemap.ps.hlsl"). Built on the first request and kept; hot reload rebuilds it when either
        // file (or something it includes) changes, and a rebuild that fails keeps the program that was drawing.
        // Returns nullptr when it cannot be compiled (the error is in GetErrors()).
        std::shared_ptr<ShaderProgram> GetPostProcessShader(const std::string& pixelShaderFile);

        // The program that draws particles: Particle.vs.hlsl (camera-facing quads made from SV_VertexID and SV_InstanceID, the particles
        // read from a structured buffer: no vertex buffer, no input layout) plus Particle.ps.hlsl. Kept and hot-reloaded exactly like a
        // post-process program (it IS one in the cache; only its vertex shader differs). nullptr when it cannot be compiled.
        std::shared_ptr<ShaderProgram> GetParticleShader();
        static constexpr const char* kParticlePixelShader = "Particle.ps.hlsl";
        // Likewise for lines (LinesPass): GetPostProcessShader(kLinesPixelShader) comes with Lines.vs.hlsl.
        static constexpr const char* kLinesPixelShader = "Lines.ps.hlsl";
        // And for what a game has over its picture (ScreenPass): Screen.vs.hlsl.
        static constexpr const char* kScreenPixelShader = "Screen.ps.hlsl";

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
        // Turning it on makes the cache watch the files of every variant it has built so far, and of every one it builds later.
        void EnableHotReload(bool enable);
        // Rebuilds, right now, every variant (and shadow caster) that depends on this file. A rebuild that fails keeps the program
        // that was drawing, so a typo in the middle of an edit does not make things disappear; the error is in GetErrors().
        void ReloadShader(const std::string& shaderPath);
        void ReloadAllShaders();

        // Compile errors
        // Called for each failed compile, on the thread that asked for the shader, with the cache locked: do not call back into the cache.
        void SetErrorHandler(std::function<void(const ShaderCompileError&)> handler);
        // The failures that have not been followed by a successful compile of the same shader. Empty = everything compiles.
        std::vector<ShaderCompileError> GetErrors() const;
        size_t ErrorCount() const;

        // ========== MATERIAL GRAPHS (ShaderCacheGraphs.cpp) ==========
        // What the compiler said about a graph (MaterialGraphAsset::Id), by node. Empty: its last version compiles, or was not made yet.
        std::vector<GraphProblem> GetGraphProblems(uint64_t graph) const;
        // Is a shader of it being made? (compileGraphsAside)
        bool IsMakingGraph(uint64_t graph) const;
        // True once after Update() replaced programs: what was made for the old ones can go (ResourceCache::DropReplacedPrograms).
        bool TakeReplaced() { return std::exchange(m_GraphsReplaced, false); }
        // Changes when a program of a graph takes the place of what was drawn: pictures taken before (a thumbnail) are old then.
        uint64_t GraphGeneration() const { return m_GraphGeneration; }

        // Feature Analysis
        uint32_t AnalyzeVertexLayout(const VertexLayout& layout);
        // blended: the material's RenderState alpha-blends (it needs the Blended feature, whatever the shading model)
        // alphaTest: the material's RenderState is a cut-out (the AlphaTest feature: pixels below alpha 0.5 are discarded)
        uint32_t CombineFeatures(uint32_t layoutFeatures, ShadingModel model, bool blended, bool alphaTest);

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
            VertexLayout layout;                       // what the variant was compiled for: a hot reload compiles it again with it
            std::vector<std::string> dependencies;     // the shader files and everything they #include (normalized paths)
        };

        // Core Compilation
        // 'dependencies', when given, receives the files the program was made from: both shader files and everything they #include.
        std::shared_ptr<ShaderProgram> CreateShaderVariant(
            const ShaderVariantKey& key, const VertexLayout& layout, std::vector<std::string>* dependencies = nullptr);

        std::shared_ptr<RHI::IShader> CompileShaderFromFile(
            const std::string& path,
            RHI::ShaderStage stage,
            const std::string& defines = "",
            std::vector<std::string>* dependencies = nullptr
        );

        std::shared_ptr<ShaderProgram> ShadowCasterProgram(size_t index);       // built when first asked for
        std::shared_ptr<ShaderProgram> BuildShadowCaster(size_t index, std::vector<std::string>* dependencies);

        std::shared_ptr<ShaderProgram> BuildPostProcess(const std::string& pixelShaderFile, std::vector<std::string>* dependencies);
        static std::string VertexShaderOfPostProgram(const std::string& pixelShaderFile);   // Fullscreen.vs.hlsl, or Particle.vs.hlsl for the particle pixel shader
        // The variants with a graph have a table of their own, so that no other lookup knows of them. One entry per variant and graph; it draws
        // its last program that compiled while a newer one is made. Shadow casters and MotionPass's (what a cut-out leaves out) are in it, too.
        struct GraphKey
        {
            ShaderVariantKey variant;              // (kGraphCaster in the feature flags: a caster, the rest of them say which)
            uint64_t graph = 0;                    // MaterialGraphAsset::Id
            bool operator==(const GraphKey&) const = default;
        };
        struct GraphKeyHash { size_t operator()(const GraphKey& key) const { return ShaderVariantKeyHash{}(key.variant) ^ (static_cast<size_t>(key.graph) * 0x9E3779B97F4A7C15ull); } };
        struct GraphJob
        {
            RHI::ShaderDesc desc;
            uint32_t version = 0;                  // MaterialGraphAsset::CodeVersion
            std::string message;
            std::shared_ptr<RHI::IShader> shader;
            std::atomic<bool> done{ false };
        };
        struct GraphEntry
        {
            std::weak_ptr<const MaterialGraphAsset> graph;
            std::shared_ptr<ShaderProgram> program;        // null: none is ready
            std::shared_ptr<RHI::IShader> vertexShader;
            std::shared_ptr<GraphJob> job;                 // being made
            uint32_t asked = 0;                            // the version that was tried last (0: none)
            std::vector<std::string> dependencies;
        };
        static constexpr uint32_t kGraphCaster = 1u << 31, kGraphCasterSkinned = 1, kGraphCasterUV = 2, kGraphCasterMotion = 4;
        std::shared_ptr<ShaderProgram> GraphVariant(const ShaderVariantKey& key, const VertexLayout& layout, const Material& material);
        std::shared_ptr<ShaderProgram> GraphCaster(const VertexLayout& layout, const Material& cutout, bool motion);
        // The program of an entry, with the making of a newer one started. 'make': the vertex shader (once) and what stands before the pixel shader.
        struct GraphParts { std::string pixelShader, defines, vertexShader; std::shared_ptr<RHI::IShader> readyVertexShader; };
        std::shared_ptr<ShaderProgram> GraphProgram(const GraphKey& key, const std::shared_ptr<const MaterialGraphAsset>& graph, const std::string& code, const std::function<GraphParts()>& parts);
        void FinishGraphJob(const GraphKey& key, GraphEntry& entry);
        void UpdateGraphs();
        void RetryGraphs(const std::function<bool(const std::vector<std::string>&)>& wanted);
        RHI::ShaderDesc DescribeShader(const std::string& path, RHI::ShaderStage stage, std::string source) const;

        void CollectDependencies(const std::string& path, const std::string& source, std::vector<std::string>& out, int depth);
        void RecordCompileResult(const std::string& file, const std::string& defines, bool ok, const std::string& message);
        void WatchFiles(const std::vector<std::string>& files);
        // Tries the variants that did not compile again, the ones 'wanted' says depend on what changed; the ones that now compile join the cache.
        void RetryFailedVariants(const std::function<bool(const std::vector<std::string>&)>& wanted, size_t& rebuilt, size_t& failed);
        static std::string NormalizePath(const std::string& path);

        // Shader Path Resolution
        std::pair<std::string, std::string> GetShaderPaths(ShadingModel model);   // from the ShadingModels table
        // The files of a variant: its model's, with TerrainPatch.vs.hlsl as the vertex shader for the GPU terrain's patch.
        std::pair<std::string, std::string> GetShaderPaths(const ShaderVariantKey& key);

        // Define String Generation
        // "#define ..." lines: the texture ones come from the slot table (MaterialSlots::GenerateTextureDefines)
        std::string GenerateDefinesString(uint32_t features, uint64_t textureMask, const VertexLayout& layout);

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
        std::shared_ptr<ShaderProgram> m_ShadowCasterPrograms[kShadowCasterPrograms];   // see ShadowCasterVariant (+ kTerrainPatchCaster)
        std::vector<std::string> m_ShadowCasterDependencies[kShadowCasterPrograms];
        struct PostEntry { std::shared_ptr<ShaderProgram> program; std::vector<std::string> dependencies; };
        std::unordered_map<std::string, PostEntry> m_PostPrograms;   // by pixel shader file name

        // Variants that did not compile. Asking for one again does not compile it again (that would be a compile per draw per frame while a
        // shader is broken): it is tried again when a file it depends on changes, or on ReloadAllShaders().
        std::unordered_map<ShaderVariantKey, VariantEntry, ShaderVariantKeyHash> m_FailedVariants;
        std::set<int> m_FailedFallbacks;                            // shading models whose fallback did not compile (same rule)

        // Compile errors: one per (file, defines) that failed and has not compiled since
        struct ErrorRecord { ShaderCompileError error; };
        std::unordered_map<std::string, ErrorRecord> m_Errors;
        std::function<void(const ShaderCompileError&)> m_ErrorHandler;

        std::unordered_map<GraphKey, GraphEntry, GraphKeyHash> m_Graphs;
        std::unordered_map<uint64_t, std::vector<GraphProblem>> m_GraphProblems;       // by graph
        size_t m_GraphJobs = 0;                                    // on their way
        bool m_GraphsReplaced = false;
        uint64_t m_GraphGeneration = 0;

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

        // The files a shader source #includes, as "directory/name" (the directory is where the including file is), in the order they
        // appear; <...> includes and ones in comments are not found. No file is read: this is only the text.
        std::vector<std::string> FindIncludes(const std::string& source, const std::string& directory);
        void SetFeature(uint32_t& flags, uint32_t feature, bool enabled);
        std::string FeaturesToString(uint32_t flags);
    }
}