#pragma once
#include "RHI/GraphicsDevice.h"
#include "resources/mesh/VertexAttribute.h"
#include "resources/material/Material.h"
#include "resources/shader/ShaderProgram.h"
#include "resources/material/graph/MaterialGraph.h"
#include "ShaderMaking.h"
#include <atomic>
#include <functional>
#include <set>
#include <memory>
#include <optional>
#include <unordered_map>
#include <string>
#include <utility>
#include <array>
#include <mutex>
#include <vector>

namespace DXEngine {

    class MaterialGraphAsset;
    class JobSystem;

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
        size_t maxCachedVariants = 256;
        size_t hotReloadCheckFrames = 30;      // with hot reload on: look at the files' modification times every this many Update() calls
        // Shaders are made by workers of the cache's own, and nobody who draws waits for one: what is not ready is drawn with the nearest one that is, or
        // left out, until Update() puts it in its place between two frames. For whatever shows frames as they come (the editor, a game). Off, asking
        // for a shader is waiting for it: every picture is a whole one (tests, tools).
        bool compileAside = false;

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
        size_t waitedFor = 0;                   // programs that somebody waited for at the moment they were needed: one after the other, not made ahead

        void Reset() {
            totalVariants = cacheHits = cacheMisses = 0;
            compilationFailures = hotReloads = waitedFor = 0;
        }

        float GetHitRate() const {
            size_t total = cacheHits + cacheMisses;
            return total > 0 ? (static_cast<float>(cacheHits) / total) * 100.0f : 0.0f;
        }

        std::string ToString() const;
    };

    
    // ==================================================================
    // ShaderCache: every shader program there is, by what it is for.
    //
    // Asking for one costs a lookup. The first time, it has to be made, and that takes from milliseconds (compiled before: ShaderBytecodeCache) to
    // seconds. With ShaderCacheConfig::compileAside no frame waits for that:
    //   * Before a scene is shown, the renderer asks for everything the scene can need, seen or not (Renderer, ShadersAhead.h), and waits for all
    //     of it at once behind the loading bar (Finish), made side by side.
    //   * What turns up later all the same (a material that was changed, a thing that starts to fade) is made while the frames go on.
    // Whoever takes a picture that stays (a probe, a thumbnail) can see by Unanswered() whether something was missing in it.
    //
    // Within a frame a request always gets the same answer: the depth pre-pass and the colour pass must draw with the same program.
    // ==================================================================
    class ShaderCache {
    public:
        explicit ShaderCache(std::shared_ptr<RHI::IGraphicsDevice> device);
        ~ShaderCache();

        // Initialization
        bool Initialize(const ShaderCacheConfig& config = {});
        void Shutdown();
        // Once per frame (the Renderer does it), before anything is drawn: puts in place what the workers have made, counts frames, and with hot
        // reload on, every hotReloadCheckFrames frames looks for shader files that changed (a variant's own files and everything they #include) and
        // makes the programs that came from them again.
        void Update();

        // ---- made aside (ShaderCacheConfig::compileAside)
        // How many are being made.
        size_t Making() const;
        // Is this post-process program (GetPostProcessShader) being made? Then that there is none is no error.
        bool IsMaking(const std::string& pixelShaderFile) const;
        // Waits until none is, puts them in place and says how far it is ("preparing the shaders", LoadProgress). Not in the middle of a picture.
        void Finish();
        // What is asked for in 'ask' is made aside even while somebody waits (Waiting): it is asked for to be made side by side.
        // 'canWait': of no picture that is shown: Finish does not wait for those.
        void Ahead(const std::function<void()>& ask, bool canWait = false);
        // Goes up with every request that got the nearest thing or nothing because its shader is still being made. The same before and after a
        // picture: it is as it should be.
        uint64_t Unanswered() const;
        // While one of these lives, whoever asks waits, as without compileAside.
        class Waiting {
        public:
            explicit Waiting(ShaderCache& cache) : m_Cache(cache) { ++m_Cache.m_Waiting; }
            ~Waiting() { --m_Cache.m_Waiting; }
            Waiting(const Waiting&) = delete;
            Waiting& operator=(const Waiting&) = delete;
        private:
            ShaderCache& m_Cache;
        };

        // Main Interface - Get shader for mesh/material combination. Null: it is being made and nothing like it is there (leave the draw out), or
        // neither it nor the fallback compiles.
        std::shared_ptr<ShaderProgram> GetShaderForMaterial(
            const VertexLayout& layout,
            const Material* material,
            uint32_t passFeatures = 0           // ShaderFeature::AmbientTarget, SolidPart, WaterRipples
        );

        // Direct variant access
        // 'layout' is what the key's layoutHash was made from.
        std::shared_ptr<ShaderProgram> GetShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout);
        std::shared_ptr<ShaderProgram> GetFallbackShader(ShadingModel model);

        // The depth-only program the shadow pass draws casters with (ShadowCaster.vs.hlsl). Two variants for solid casters:
        // static and skinned (decided by the mesh's vertex layout), because a depth pass needs nothing but the position.
        //
        // `cutout` is the caster's material when it is a CUT-OUT (RenderState::alphaTest; null for everything else): the program
        // then also has a pixel shader (ShadowCaster.ps.hlsl) that discards the holes of the material's picture, so a leaf card
        // casts the shadow of its leaf. Only the two slots that decide alpha split the variants (diffuse texture, opacity map),
        // and only when the mesh has UVs to read them with: a cut-out without pictures is one variant per layout kind.
        // Returns nullptr when the shader cannot be compiled, or is not ready.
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
        // Returns nullptr when it cannot be compiled (the error is in GetErrors()), or is not ready (IsMaking).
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

        // Cache Management
        void ClearCache();
        void PruneUnusedVariants();

        // Hot Reload
        // Turning it on makes the cache watch the files of every variant it has built so far, and of every one it builds later.
        void EnableHotReload(bool enable);
        // Makes every program that depends on this file again (right now; with compileAside, by the workers). One that does not compile any more
        // keeps the program that was drawing, so a typo in the middle of an edit does not make things disappear; the error is in GetErrors().
        void ReloadShader(const std::string& shaderPath);
        void ReloadAllShaders();

        // Compile errors
        // Called for each failed compile, on the thread that draws, with the cache locked: do not call back into the cache.
        void SetErrorHandler(std::function<void(const ShaderCompileError&)> handler);
        // The failures that have not been followed by a successful compile of the same shader. Empty = everything compiles.
        std::vector<ShaderCompileError> GetErrors() const;
        size_t ErrorCount() const;

        // ========== MATERIAL GRAPHS (ShaderCacheGraphs.cpp) ==========
        // What the compiler said about a graph (MaterialGraphAsset::Id), by node. Empty: its last version compiles, or was not made yet.
        std::vector<GraphProblem> GetGraphProblems(uint64_t graph) const;
        // Is a shader of it being made?
        bool IsMakingGraph(uint64_t graph) const;
        // True once after Update() replaced programs: what was made for the old ones can go (ResourceCache::DropReplacedPrograms).
        bool TakeReplaced() { return std::exchange(m_Replaced, false); }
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
        // One program: what it is made of, and what there is of it. The same for all of them, whatever they are for.
        enum class Kind : uint8_t { Variant, Fallback, Other };
        struct Entry {
            Kind kind = Kind::Other;
            bool failed = false;                       // it does not compile. Asking again does not try again (that would be a compile per draw per frame
                                                       // while a shader is broken): a file it depends on has to change, or ReloadAllShaders()
            bool stale = false;                        // a file changed while it was being made: once more
            ShaderRecipe recipe;                       // empty: nobody has asked for it
            std::shared_ptr<ShaderProgram> program;    // what is drawn with. Null: it is being made, or it does not compile
            std::shared_ptr<ShaderMaking> job;         // being made
            std::vector<std::string> dependencies;     // the shader files and everything they #include (normalized paths)
            size_t lastUsedFrame = 0;
            std::shared_ptr<ShaderProgram> nearest;    // a variant's, while it is being made: what stands in for it, looked for once ...
            uint64_t nearestOf = UINT64_MAX;           // ... for each time something was put in place (m_Placed)
        };
        // All with the lock held.
        std::shared_ptr<ShaderProgram> ProgramOf(Entry& entry);        // makes it, or has it made, when there is none
        void Begin(Entry& entry, bool again);
        std::shared_ptr<ShaderMaking> Order(ShaderRecipe recipe, bool again);      // done already when it is waited for
        void Place(Entry& entry);                                      // its job is done: takes over what came of it
        bool Waits() const { return !m_Config.compileAside || (m_Waiting > 0 && !m_Ahead); }
        void PlaceWhatIsDone();
        void ForEachEntry(const std::function<void(Entry&)>& use);
        void Reload(const std::function<bool(const std::vector<std::string>&)>& wanted, const std::string& what);
        void ReloadCounted(std::optional<bool> made);
        std::shared_ptr<ShaderProgram> Nearest(const ShaderVariantKey& key, Entry& entry);
        std::shared_ptr<ShaderProgram> Variant(const ShaderVariantKey& key, const VertexLayout& layout, bool& broken);

        ShaderRecipe VariantRecipe(const ShaderVariantKey& key, const VertexLayout& layout);
        ShaderRecipe CasterRecipe(size_t index) const;
        std::shared_ptr<ShaderProgram> ShadowCasterProgram(size_t index);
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
        struct GraphEntry
        {
            std::weak_ptr<const MaterialGraphAsset> graph;
            std::shared_ptr<ShaderProgram> program;        // null: none is ready
            std::shared_ptr<RHI::IShader> vertexShader;
            std::shared_ptr<ShaderMaking> job;             // being made
            uint32_t asked = 0;                            // the version that was tried last (0: none)
            std::vector<std::string> dependencies;
        };
        static constexpr uint32_t kGraphCaster = 1u << 31, kGraphCasterSkinned = 1, kGraphCasterUV = 2, kGraphCasterMotion = 4;
        std::shared_ptr<ShaderProgram> GraphVariant(const ShaderVariantKey& key, const VertexLayout& layout, const Material& material);
        std::shared_ptr<ShaderProgram> GraphCaster(const VertexLayout& layout, const Material& cutout, bool motion);
        // The program of an entry, with the making of a newer one started. 'make': what it is made of, all but the graph's text.
        std::shared_ptr<ShaderProgram> GraphProgram(const GraphKey& key, const std::shared_ptr<const MaterialGraphAsset>& graph, const std::string& code, const std::function<ShaderRecipe()>& make);
        void FinishGraphJob(const GraphKey& key, GraphEntry& entry);
        void ForgetGraphs();
        void RetryGraphs(const std::function<bool(const std::vector<std::string>&)>& wanted);
        void RecordCompileResult(const std::string& file, const std::string& defines, bool ok, const std::string& message);
        void TakeOver(ShaderMaking& job, std::vector<std::string>& dependencies);     // what a finished job says and which files it is of
        // Shader Path Resolution
        std::pair<std::string, std::string> GetShaderPaths(ShadingModel model);   // from the ShadingModels table
        // The files of a variant: its model's, with TerrainPatch.vs.hlsl as the vertex shader for the GPU terrain's patch.
        std::pair<std::string, std::string> GetShaderPaths(const ShaderVariantKey& key);

        // Define String Generation
        // "#define ..." lines: the texture ones come from the slot table (MaterialSlots::GenerateTextureDefines)
        std::string GenerateDefinesString(uint32_t features, uint64_t textureMask, const VertexLayout& layout);

        // Hot Reload Support
        void CheckForFileChanges();

        // Utility
        void LogError(const std::string& message);
        void LogWarning(const std::string& message);
        void LogInfo(const std::string& message);

    private:
        std::shared_ptr<RHI::IGraphicsDevice> m_Device;
        ShaderCacheConfig m_Config;
        ShaderCacheStats m_Stats;

        // Cache Storage
        std::unordered_map<ShaderVariantKey, Entry, ShaderVariantKeyHash> m_VariantCache;
        std::unordered_map<ShadingModel, Entry> m_FallbackShaders;
        std::array<Entry, kShadowCasterPrograms> m_Casters;          // see ShadowCasterVariant (+ kTerrainPatchCaster)
        std::unordered_map<std::string, Entry> m_PostPrograms;       // by pixel shader file name

        // Made aside
        std::unique_ptr<JobSystem> m_Workers;                        // the cache's own: a shader must not queue behind a hundred textures
        std::shared_ptr<ShaderQueue> m_Queue;              // what they have to do
        size_t m_Making = 0;                                         // jobs that were begun aside and whose program is not in place
        int m_Waiting = 0;
        bool m_Ahead = false, m_CanWait = false;
        size_t Awaited();                                  // being made, and not one that can wait
        uint64_t m_Unanswered = 0;
        uint64_t m_Placed = 0;                                       // goes up when a program is put in place
        struct { std::string what; size_t left = 0, made = 0, failed = 0; } m_Reload;      // the last one, until all of it is made

        // Compile errors: one per (file, defines) that failed and has not compiled since
        struct ErrorRecord { ShaderCompileError error; };
        std::unordered_map<std::string, ErrorRecord> m_Errors;
        std::function<void(const ShaderCompileError&)> m_ErrorHandler;

        std::unordered_map<GraphKey, GraphEntry, GraphKeyHash> m_Graphs;
        std::unordered_map<uint64_t, std::vector<GraphProblem>> m_GraphProblems;       // by graph
        bool m_Replaced = false;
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