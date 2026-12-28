#include "dxpch.h"
#include "core/Log.h"
#include "core/LoadProgress.h"
#include "assets/EngineRoot.h"
#include "ShaderCache.h"
#include <filesystem>
#include <fstream>


namespace DXEngine
{
	namespace
	{
		// a material that has no graph (any more) may still have pictures that were chosen for one: they make no variants
		constexpr uint64_t kGraphPictures = 0xFFull << static_cast<uint32_t>(TextureSlot::GraphColor0);
		static_assert(static_cast<uint32_t>(TextureSlot::GraphData3) - static_cast<uint32_t>(TextureSlot::GraphColor0) == 7);
	}

	std::string ShaderCacheStats::ToString() const {
		std::ostringstream oss;
		oss << "Shader Cache Statistics:\n";
		oss << "  Total Variants: " << totalVariants << "\n";
		oss << "  Cache Hit Rate: " << GetHitRate() << "%\n";
		oss << "  Cache Hits: " << cacheHits << "\n";
		oss << "  Cache Misses: " << cacheMisses << "\n";
		oss << "  Compilation Failures: " << compilationFailures << "\n";
		oss << "  Hot Reloads: " << hotReloads << "\n";
		return oss.str();
	}

	ShaderCache::ShaderCache(std::shared_ptr<RHI::IGraphicsDevice> device)
		:m_Device(device)
	{
		if (!m_Device)
		{
			throw std::runtime_error("ShaderCache: Device cannot be null");
		}
	}

	ShaderCache::~ShaderCache()
	{
		Shutdown();
	}

	bool ShaderCache::Initialize(const ShaderCacheConfig& config)
	{
		if (m_Initialized)
		{
			LogWarning("ShaderCache already initialized");
			return true;
		}
		m_Config = config;
		m_Stats.Reset();

		// A relative folder ("assets/shaders/", the default) is the engine's: under the engine root, not the working directory (which
		// is the project in the editor).
		if (!m_Config.shaderDirectory.empty() && std::filesystem::path(m_Config.shaderDirectory).is_relative())
		{
			m_Config.shaderDirectory = (EngineRoot::Get() / m_Config.shaderDirectory).generic_string();
			if (m_Config.shaderDirectory.back() != '/') m_Config.shaderDirectory += '/';
		}

		//Verify shader directry exists
		if (!std::filesystem::exists(m_Config.shaderDirectory)) {
			LogError("Shader directory does not exist: " + m_Config.shaderDirectory);
			return false;
		}

		LogInfo("ShaderCache: Initializing...");

		// Load the base shader of every shading model (the file names come from the ShadingModels table)
		for (const ShadingModelInfo& info : ShadingModels::All())
			LoadBaseShader(info.name, info.vertexShader, info.pixelShader);

		//precompile common variants
		if (m_Config.precompileCommonVariants)
		{
			PrecompileCommonVariants();
		}

		m_Initialized = true;
		LogInfo("ShaderCache initialized successfully");
		return true;
	}

	void ShaderCache::Shutdown()
	{
		if (!m_Initialized) return;

		std::lock_guard<std::mutex> lock(m_CacheMutex);

		m_BaseShaders.clear();
		m_VariantCache.clear();
		m_FallbackShaders.clear();
		for (auto& program : m_ShadowCasterPrograms) program.reset();
		m_PostPrograms.clear();
		for (auto& [key, entry] : m_Graphs) if (entry.job) entry.job->done.wait(false);      // (they use the device)
		m_Graphs.clear();
		m_GraphProblems.clear();
		m_GraphJobs = 0;
		m_FileTimestamps.clear();

		m_Initialized = false;
		LogInfo("ShaderCache: Shutdown complete");
	}
	
	void ShaderCache::Update()
	{
		if (!m_Initialized)
			return;

		m_CurrentFrame++;

		// with hot reload on, look at the files' modification times now and then (not every frame: it is a system call per file)
		const size_t every = std::max<size_t>(1, m_Config.hotReloadCheckFrames);
		if (m_Config.enableHotReload && (m_CurrentFrame % every == 0)) {
			CheckForFileChanges();
		}
		UpdateGraphs();
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetShaderForMaterial(const VertexLayout& layout, const Material* material, uint32_t passFeatures)
	{
		if (!m_Initialized) {
			LogError("ShaderCache not initialized");
			return GetFallbackShader(ShadingModel::Lit);
		}

		if (!material) {
			LogWarning("Material is null, using fallback");
			return GetFallbackShader(ShadingModel::Lit);
		}

		// Build the variant key: four integers (this runs for every draw)
		ShaderVariantKey key;
		key.model = material->GetShadingModel();
		key.layoutHash = layout.GetHash();
		const RenderState drawn = material->GetDrawnState();
		key.featureFlags = CombineFeatures(AnalyzeVertexLayout(layout), key.model, DXEngine::IsBlended(drawn), drawn.alphaTest) | passFeatures;
		if (drawn.fades && DXEngine::IsBlended(drawn)) key.featureFlags |= ShaderFeature::Fades;
		if (material->IsFading()) key.featureFlags |= material->IsAlphaTest() ? ShaderFeature::FadesCutout : ShaderFeature::FadesWhole;
		if (material->IsGlass()) key.featureFlags |= ShaderFeature::Glass;
		key.textureMask = material->GetTextureMask() & ~kGraphPictures;      // which textures it has: decided by the slot table (a graph's: GraphVariant)

		if (material->DrawnGraph())                        // (one test for all the others)
			if (auto program = GraphVariant(key, layout, *material)) return program;

		// Try to get cached variant (the layout is only read when it has to be compiled)
		auto shader = GetShaderVariant(key, layout);
		if (!shader) {
			LogWarning("Failed to get shader variant, using fallback");
			return GetFallbackShader(material->GetShadingModel());
		}

		return shader;
	}

	size_t ShaderCache::ShadowCasterVariant(bool skinned, bool cutout, bool hasTexCoords, uint64_t textureMask)
	{
		if (!cutout)
			return skinned ? 1 : 0;
		// The pictures that decide a cut-out's alpha. Without UVs there is nothing to read them with, so they cannot split variants.
		uint32_t pictures = 0;
		if (hasTexCoords)
		{
			if (MaterialSlots::Has(textureMask, TextureSlot::Diffuse)) pictures |= 1;
			if (MaterialSlots::Has(textureMask, TextureSlot::Opacity)) pictures |= 2;
		}
		return 2 + (skinned ? 1 : 0) + 2 * static_cast<size_t>(pictures);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetShadowCasterShader(const VertexLayout& layout, const Material* cutout)
	{
		if (cutout && cutout->GraphMakesHoles())
			if (auto program = GraphCaster(layout, *cutout, false)) return program;
		const bool skinned = layout.HasAttribute(RHI::VertexAttributeType::BlendWeights);
		const bool hasUV   = layout.HasAttribute(RHI::VertexAttributeType::TexCoord0);
		const size_t index = layout.IsTerrainPatch() ? (cutout ? kTerrainPatchHoleCaster : kTerrainPatchCaster)
		                                             : ShadowCasterVariant(skinned, cutout != nullptr, hasUV, cutout ? cutout->GetTextureMask() : 0);

		return ShadowCasterProgram(index);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetMotionShader(const VertexLayout& layout, const Material* cutout)
	{
		if (layout.IsTerrainPatch() || layout.IsTerrainCliff()) return nullptr;            // the ground does not move
		if (cutout && cutout->GraphMakesHoles())
			if (auto program = GraphCaster(layout, *cutout, true)) return program;
		return ShadowCasterProgram(kFirstMotionProgram + ShadowCasterVariant(layout.HasAttribute(RHI::VertexAttributeType::BlendWeights), cutout != nullptr,
		                                                                     layout.HasAttribute(RHI::VertexAttributeType::TexCoord0), cutout ? cutout->GetTextureMask() : 0));
	}

	std::shared_ptr<ShaderProgram> ShaderCache::ShadowCasterProgram(size_t index)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		if (m_ShadowCasterPrograms[index])
			return m_ShadowCasterPrograms[index];

		auto program = BuildShadowCaster(index, &m_ShadowCasterDependencies[index]);
		if (!program)
			return nullptr;

		m_ShadowCasterPrograms[index] = program;   // (cleared with the rest in ClearCache / Shutdown)
		return program;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::BuildShadowCaster(size_t index, std::vector<std::string>* dependencies)
	{
		if (index == kTerrainPatchCaster || index == kTerrainPatchHoleCaster)
		{
			// the GPU terrain: its own vertex shader, the position alone; with holes also the cell, and a pixel shader that leaves them out
			const bool holes = index == kTerrainPatchHoleCaster;
			const std::string defines = std::string("#define TERRAIN_PATCH 1\n#define TERRAIN_PATCH_DEPTH_ONLY 1\n")
			                          + (holes ? "#define TERRAIN_PATCH_HOLES 1\n" : "");
			std::shared_ptr<RHI::IShader> vs, ps;
			try
			{
				vs = CompileShaderFromFile(m_Config.shaderDirectory + "TerrainPatch.vs.hlsl", RHI::ShaderStage::Vertex, defines, dependencies);
				if (holes) ps = CompileShaderFromFile(m_Config.shaderDirectory + "ShadowCaster.ps.hlsl", RHI::ShaderStage::Pixel, defines, dependencies);
			}
			catch (const std::exception& e) { LogError("Terrain patch shadow shader failed to compile: " + std::string(e.what())); }
			if (!vs || (holes && !ps)) return nullptr;
			auto program = ShaderProgram::CreateDepthOnly(vs, ps);
			if (!program || !program->IsValid()) return nullptr;
			if (dependencies) WatchFiles(*dependencies);
			return program;
		}

		// the variant number says everything (ShadowCasterVariant): solid 0 / 1, cut-out 2 + skinned + 2 * pictures
		const bool motion = index >= kFirstMotionProgram;
		if (motion) index -= kFirstMotionProgram;
		const bool cutout  = index >= 2;
		const bool skinned = cutout ? ((index - 2) & 1) != 0 : index == 1;
		const uint32_t pictures = cutout ? static_cast<uint32_t>((index - 2) >> 1) : 0;

		std::string defines;
		if (motion) defines += "#define MOTION_VECTORS 1\n";
		if (skinned) defines += "#define HAS_SKINNING_ATTRIBUTES 1\n";
		if (cutout)
		{
			defines += "#define SHADOW_ALPHA_TEST 1\n";
			if (pictures != 0)
			{
				uint64_t mask = 0;
				if (pictures & 1) mask |= MaterialSlots::MaskBit(TextureSlot::Diffuse);
				if (pictures & 2) mask |= MaterialSlots::MaskBit(TextureSlot::Opacity);
				defines += "#define HAS_TEXCOORDS_ATTRIBUTE 1\n";                 // the UV is passed on to be read
				defines += MaterialSlots::GenerateTextureDefines(mask);             // HAS_DIFFUSE_TEXTURE / HAS_OPACITY_MAP, from the slot table
			}
		}

		const std::string vsPath = m_Config.shaderDirectory + "ShadowCaster.vs.hlsl";
		const std::string psPath = m_Config.shaderDirectory + "ShadowCaster.ps.hlsl";

		std::shared_ptr<RHI::IShader> vs, ps;
		try
		{
			vs = CompileShaderFromFile(vsPath, RHI::ShaderStage::Vertex, defines, dependencies);
			if (cutout || motion)
				ps = CompileShaderFromFile(psPath, RHI::ShaderStage::Pixel, defines, dependencies);     // only a cut-out has one, or what writes the motion
		}
		catch (const std::exception& e)
		{
			LogError("Shadow caster shader failed to compile: " + std::string(e.what()));
		}
		if (!vs || ((cutout || motion) && !ps))
			return nullptr;

		auto program = motion ? std::make_shared<ShaderProgram>(vs, ps) : ShaderProgram::CreateDepthOnly(vs, ps);
		if (!program || !program->IsValid())
			return nullptr;
		if (dependencies) WatchFiles(*dependencies);
		return program;
	}

	std::string ShaderCache::VertexShaderOfPostProgram(const std::string& pixelShaderFile)
	{
		// All draw with no vertex buffer: the vertex shader builds its geometry from SV_VertexID (and SV_InstanceID).
		if (pixelShaderFile == kLinesPixelShader) return "Lines.vs.hlsl";
		if (pixelShaderFile == kScreenPixelShader) return "Screen.vs.hlsl";
		return pixelShaderFile == kParticlePixelShader ? "Particle.vs.hlsl" : "Fullscreen.vs.hlsl";
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetParticleShader()
	{
		return GetPostProcessShader(kParticlePixelShader);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetPostProcessShader(const std::string& pixelShaderFile)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto it = m_PostPrograms.find(pixelShaderFile);
		if (it != m_PostPrograms.end())
			return it->second.program;                       // (a program that failed to build is not stored: it is retried when a file changes)

		PostEntry entry;
		entry.program = BuildPostProcess(pixelShaderFile, &entry.dependencies);
		if (!entry.program)
			return nullptr;
		return m_PostPrograms.emplace(pixelShaderFile, std::move(entry)).first->second.program;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::BuildPostProcess(const std::string& pixelShaderFile, std::vector<std::string>* dependencies)
	{
		std::shared_ptr<RHI::IShader> vs, ps;
		try
		{
			// both are compiled even when the first fails: both errors are reported
			vs = CompileShaderFromFile(m_Config.shaderDirectory + VertexShaderOfPostProgram(pixelShaderFile), RHI::ShaderStage::Vertex, std::string(), dependencies);
			ps = CompileShaderFromFile(m_Config.shaderDirectory + pixelShaderFile, RHI::ShaderStage::Pixel, std::string(), dependencies);
		}
		catch (const std::exception& e)
		{
			LogError("Post-process shader '" + pixelShaderFile + "' failed to compile: " + std::string(e.what()));
		}
		if (dependencies) WatchFiles(*dependencies);          // watched even when it failed: fixing the file must rebuild it
		if (!vs || !ps)
			return nullptr;

		auto program = std::make_shared<ShaderProgram>(vs, ps);
		return program->IsValid() ? program : nullptr;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto it = m_VariantCache.find(key);
		if (it != m_VariantCache.end())
		{
			m_Stats.cacheHits++;
			it->second.lastUsedFrame = m_CurrentFrame;
			return it->second.program;
		}

		if (m_FailedVariants.find(key) != m_FailedVariants.end())
			return nullptr;                                 // it did not compile and nothing it depends on has changed since

		m_Stats.cacheMisses++;

		//Create a new variant
		std::vector<std::string> dependencies;
		auto program = CreateShaderVariant(key, layout, &dependencies);
		if (program)
		{
			VariantEntry entry;
			entry.program = program;
			entry.lastUsedFrame = m_CurrentFrame;
			entry.layout = layout;                         // (only on a miss: this copy is not made per draw)
			entry.dependencies = std::move(dependencies);

			auto [vsPath, psPath] = GetShaderPaths(key);

			entry.vsPath = vsPath;
			entry.psPath = psPath;
			m_VariantCache[key] = entry;
			m_Stats.totalVariants++;

			LogInfo("Created shader variant: " + key.ToString());
		}
		else {
			m_Stats.compilationFailures++;
			LogError("Failed to create shader variant: " + key.ToString());
			VariantEntry failed;                            // remembered, with what a reload needs to try it again
			auto [failedVs, failedPs] = GetShaderPaths(key);
			failed.vsPath = failedVs;
			failed.psPath = failedPs;
			failed.layout = layout;
			failed.dependencies = std::move(dependencies);
			WatchFiles(failed.dependencies);
			m_FailedVariants[key] = std::move(failed);
		}

		return program;
	}

	std::shared_ptr<ShaderProgram>ShaderCache::GetFallbackShader(ShadingModel model)
	{
		// Check if we have a fallback for this material type
		auto it = m_FallbackShaders.find(model);
		if (it != m_FallbackShaders.end()) {
			return it->second;
		}
		if (m_FailedFallbacks.count(static_cast<int>(model)))
			return nullptr;                                 // it did not compile; tried again when a shader file changes (a reload forgets this)

		// Create minimal fallback shader
		VertexLayout fallbackLayout;
		fallbackLayout.Position();

		switch (model) {
		case ShadingModel::Sky:
			fallbackLayout.Normal();
			break;
		default:
			fallbackLayout.Normal();
			fallbackLayout.TexCoord(0);
			break;
		}

		fallbackLayout.Finalize();

		ShaderVariantKey key;
		key.model = model;
		key.layoutHash = fallbackLayout.GetHash();
		key.featureFlags = AnalyzeVertexLayout(fallbackLayout);
		std::vector<std::string> dependencies;
		auto fallback = CreateShaderVariant(key, fallbackLayout, &dependencies);
		if (fallback) {
			m_FallbackShaders[model] = fallback;
		}
		else {
			m_FailedFallbacks.insert(static_cast<int>(model));
			WatchFiles(dependencies);
		}

		return fallback;
	}

	bool ShaderCache::LoadBaseShader(const std::string& name, const std::string& vsPath, const std::string& psPath)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		std::string fullVsPath = m_Config.shaderDirectory + vsPath;
		std::string fullPsPath = m_Config.shaderDirectory + psPath;

		//Compile Shaders without defines
		auto vsShader = CompileShaderFromFile(fullVsPath, RHI::ShaderStage::Vertex);
		auto psShader = CompileShaderFromFile(fullPsPath, RHI::ShaderStage::Pixel);

		if (!vsShader || !psShader)
		{
			LogError("Failed to load base shader: " + name);
			return false;
		}
		try
		{
			auto program = std::make_shared<ShaderProgram>(vsShader, psShader);
			ShaderEntry entry;
			entry.program = program;
			entry.vsPath = fullVsPath;
			entry.psPath = fullPsPath;
			entry.lastModified = GetFileModificationTime(fullVsPath);

			m_BaseShaders[name] = entry;
			LogInfo("loaded Base Shader: " + name);
			return true;
		}
		catch (const std::exception& e)
		{
			LogError("Failed to create shader program for " + name + ": " + e.what());
			return false;
		}
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetBaseShader(const std::string& name) {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		auto it = m_BaseShaders.find(name);
		if (it != m_BaseShaders.end()) {
			return it->second.program;
		}

		LogWarning("Base shader not found: " + name);
		return nullptr;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::CreateShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout, std::vector<std::string>* dependencies)
	{
		auto [vsPath, psPath] = GetShaderPaths(key);

		// Check if shader files exist (one that does not is an error the user can see; creating it later rebuilds this variant)
		const bool vsExists = std::filesystem::exists(vsPath), psExists = std::filesystem::exists(psPath);
		for (const std::string* path : { &vsPath, &psPath }) {
			const bool exists = path == &vsPath ? vsExists : psExists;
			RecordCompileResult(*path, "missing", exists, "the shader file does not exist: the fallback shader is used instead");
			if (!exists && dependencies) dependencies->push_back(NormalizePath(*path));
		}
		if (!vsExists || !psExists) {
			LogError("Shader files not found: " + vsPath + " or " + psPath);

			// Try fallback
			vsPath = m_Config.shaderDirectory + m_Config.fallbackVertexShader;
			psPath = m_Config.shaderDirectory + m_Config.fallbackPixelShader;

			if (!std::filesystem::exists(vsPath) || !std::filesystem::exists(psPath)) {
				LogError("Fallback shader files not found");
				return nullptr;
			}
		}

		// Generate defines
		std::string defines = GenerateDefinesString(key.featureFlags, key.textureMask, layout);

		// Compile with defines
		auto vsShader = CompileShaderFromFile(vsPath, RHI::ShaderStage::Vertex, defines, dependencies);
		auto psShader = CompileShaderFromFile(psPath, RHI::ShaderStage::Pixel, defines, dependencies);   // (both are compiled even when the first fails: both errors are reported)


		if (!vsShader || !psShader) {
			return nullptr;
		}

		try {
			auto program = std::make_shared<ShaderProgram>(vsShader, psShader);

			// Watch every file it was made from (the cache looks at them only when hot reload is on)
			if (dependencies) WatchFiles(*dependencies);

			return program;
		}
		catch (const std::exception& e) {
			LogError("Failed to create shader program: " + std::string(e.what()));
			return nullptr;
		}

	}

	std::shared_ptr<RHI::IShader> ShaderCache::CompileShaderFromFile(
		const std::string& path,
		RHI::ShaderStage stage,
		const std::string& defines,
		std::vector<std::string>* dependencies)
	{
		// Load source
		std::string source = LoadShaderSource(path);
		if (source.empty()) {
			LogError("Failed to load shader source: " + path);
			RecordCompileResult(path, defines, false, "cannot read the shader file (missing or empty)");
			return nullptr;
		}
		if (dependencies) CollectDependencies(path, source, *dependencies, 0);   // watched even when this compile fails: fixing the file must reload it

		// Prepend: the texture declarations (generated from the slot table, so no shader declares a texture register by
		// hand), then the #defines. "#line 1" makes compiler messages count from the shader file's own first line again
		// instead of from the top of this generated text.
		std::string finalSource = MaterialSlots::GenerateHlslDeclarations() + defines + "\n#line 1\n" + source;

		//Shader Desc
		RHI::ShaderDesc desc = DescribeShader(path, stage, std::move(finalSource));

		std::string message;
		desc.errorOutput = &message;

		//retuns compiled shader (made in milliseconds when it was compiled before: ShaderBytecodeCache; else up to seconds, with the bar)
		const LoadProgress::Scope loading("preparing the shaders");
		std::shared_ptr<RHI::IShader> shader;
		try { shader = m_Device->CreateShader(desc); }
		catch (const std::exception& e) { if (message.empty()) message = e.what(); }     // (the device throws when it does not compile)
		if (shader) {
			RecordCompileResult(path, defines, true, std::string());
		}
		else {
			if (message.empty()) message = "the shader could not be compiled";
			RecordCompileResult(path, defines, false, message);
		}
		return shader;
	}

	RHI::ShaderDesc ShaderCache::DescribeShader(const std::string& path, RHI::ShaderStage stage, std::string source) const
	{
		RHI::ShaderDesc desc;
		desc.debugName = path;
		desc.sourceCode = std::move(source);
		desc.stage = stage;
		desc.entryPoint = "main";

		// Set compilation flags based on config
		if (m_Config.enableDebugInfo) {
			desc.enableDebug = true;
			desc.optimizationLevel = RHI::OptimizationLevel::None;
		}
		else if (m_Config.enableOptimization) {
			desc.enableDebug = false;													//TO-DO Improve optimization Selection
			desc.optimizationLevel = RHI::OptimizationLevel::Level3;
		}
		else {
			desc.enableDebug = false;
			desc.optimizationLevel = RHI::OptimizationLevel::Level1;
		}
		return desc;
	}

	uint32_t ShaderCache::AnalyzeVertexLayout(const VertexLayout& layout) {
		// one mask for the whole layout (computed once, in VertexLayout::Finalize): six bit tests per draw, no search
		const uint32_t mask = layout.GetAttributeMask();
		auto has = [mask](RHI::VertexAttributeType type) { return (mask >> static_cast<uint32_t>(type)) & 1u; };

		uint32_t features = 0;
		if (has(RHI::VertexAttributeType::TexCoord0))    features |= ShaderFeature::HasTexCoords;
		if (has(RHI::VertexAttributeType::Normal))       features |= ShaderFeature::HasNormals;
		if (has(RHI::VertexAttributeType::Tangent))      features |= ShaderFeature::HasTangents;
		if (has(RHI::VertexAttributeType::Color0))       features |= ShaderFeature::HasVertexColors;
		if (has(RHI::VertexAttributeType::BlendWeights)) features |= ShaderFeature::HasSkinning;
		if (has(RHI::VertexAttributeType::TexCoord1))    features |= ShaderFeature::HasSecondTexCoords;
		if (has(RHI::VertexAttributeType::Custom) && layout.IsTerrainPatch())
			features |= ShaderFeature::TerrainPatch | ShaderFeature::HasNormals | ShaderFeature::HasTangents | ShaderFeature::HasTexCoords;
		if (has(RHI::VertexAttributeType::Custom) && layout.IsTerrainCliff())
			features |= ShaderFeature::TerrainPatch | ShaderFeature::TerrainCliff | ShaderFeature::HasNormals | ShaderFeature::HasTangents | ShaderFeature::HasTexCoords;
		return features;
	}

	uint32_t ShaderCache::CombineFeatures(uint32_t layoutFeatures, ShadingModel model, bool blended, bool alphaTest)
	{
		uint32_t combined = layoutFeatures;

		// A model lit by the scene can RECEIVE shadows. It is a compile-time feature on purpose (one variant, not two): a light
		// with no shadow, or an object with receiveShadows off, skips the lookup at run time.
		if (ShadingModels::Info(model).litByScene)
			combined |= ShaderFeature::Lighting | ShaderFeature::Shadows;

		// Blending is render STATE, not a shading model: any model can be blended, and then only needs to drop the pixels that
		// would be invisible anyway.
		if (blended)
			combined |= ShaderFeature::Blended;

		// Cut-out (alpha test) is render state too: any model can have holes. It is part of the variant key, so a material that
		// switches it on gets its own variant and every other material keeps the one it had.
		if (alphaTest)
			combined |= ShaderFeature::AlphaTest;

		return combined;
	}

	// ========== DEFINE STRING GENERATION ==========
	std::string ShaderCache::GenerateDefinesString(uint32_t features, uint64_t textureMask, const VertexLayout& layout) {
		std::ostringstream defines;

		// Texture features (HAS_DIFFUSE_TEXTURE, HAS_NORMAL_MAP, ... plus HAS_DETAIL_TEXTURES and ENABLE_PARALLAX_MAPPING):
		// one function reads the slot table. This used to be thirteen hand-written if-lines.
		defines << MaterialSlots::GenerateTextureDefines(textureMask);

		// Vertex attribute features
		if (features & ShaderFeature::HasTexCoords)
			defines << "#define HAS_TEXCOORDS_ATTRIBUTE 1\n";
		if (features & ShaderFeature::HasNormals)
			defines << "#define HAS_NORMAL_ATTRIBUTE 1\n";
		if (features & ShaderFeature::HasTangents)
			defines << "#define HAS_TANGENT_ATTRIBUTE 1\n";
		if (features & ShaderFeature::HasVertexColors)
			defines << "#define HAS_VERTEX_COLOR_ATTRIBUTE 1\n";
		if (features & ShaderFeature::HasSecondTexCoords)
			defines << "#define HAS_SECOND_UV_ATTRIBUTE 1\n";
		if (features & ShaderFeature::HasSkinning)
			defines << "#define HAS_SKINNING_ATTRIBUTES 1\n";
		if (features & ShaderFeature::TerrainPatch)
			defines << "#define TERRAIN_PATCH 1\n";
		if (features & ShaderFeature::TerrainCliff)
			defines << "#define TERRAIN_CLIFF 1\n";

		// Rendering features
		if (features & ShaderFeature::Shadows)
			defines << "#define ENABLE_SHADOWS 1\n";
		if (features & ShaderFeature::AmbientTarget)
			defines << "#define WRITES_AMBIENT 1\n";
		if (features & ShaderFeature::Glass)
			defines << "#define IS_GLASS 1\n";
		if (features & ShaderFeature::WaterRipples)
			defines << "#define WATER_RIPPLES 1\n";
		if (features & ShaderFeature::WaterWaves)
			defines << "#define WATER_WAVES 1\n";
		if (features & ShaderFeature::GivesWay)
			defines << "#define GIVES_WAY 1\n";
		if (features & ShaderFeature::Blended)
			defines << "#define IS_BLENDED 1\n";
		if (features & ShaderFeature::FadesWhole)
			defines << "#define FADES_WHOLE 1\n";
		if (features & ShaderFeature::FadesCutout)
			defines << "#define FADES_CUTOUT 1\n";
		if ((features & ShaderFeature::AlphaTest) || (features & ShaderFeature::Blended))
			defines << "#define ENABLE_ALPHA_TEST 1\n";
		// Two different jobs for the same discard. A CUT-OUT material wants the hard 0.5 of the cut-out convention (the shaders'
		// default, so nothing is defined). A BLENDED one only wants to skip pixels that would be invisible anyway: 0.1. A material
		// that is both asked for the cut-out explicitly, so its holes are where the artist painted them.
		// The draw of a blended surface's solid pixels alone leaves out all the others (kSolidAlpha).
		if (features & ShaderFeature::SolidPart)
			defines << "#define ALPHA_TEST_THRESHOLD " << kSolidAlpha << "\n";
		else if ((features & ShaderFeature::Fades) && !(features & ShaderFeature::AlphaTest))
			defines << "#define ALPHA_TEST_THRESHOLD 0.002\n";           // (at 0.1 the last tenth of it would go all at once)
		else if ((features & ShaderFeature::Blended) && !(features & ShaderFeature::AlphaTest))
			defines << "#define ALPHA_TEST_THRESHOLD 0.1\n";

		return defines.str();
	}

	void ShaderCache::PrecompileCommonVariants() {
		LogInfo("Precompiling common shader variants...");

		// Common vertex layouts
		std::vector<VertexLayout> layouts = {
			VertexLayout::CreateBasic(),    // Position, Normal, TexCoord
			VertexLayout::CreateLit(),      // + Tangent
			VertexLayout::CreateSkinned()   // + Blend data
		};

		// Common material types
		// (a blended material is the same model with the Blended feature: the common blended Lit variant is added below)
		std::vector<ShadingModel> models = {
			ShadingModel::Lit,
			ShadingModel::Unlit
		};

		size_t variantsCompiled = 0;

		for (auto& layout : layouts) {
			layout.Finalize();

			for (ShadingModel model : models) {
				ShaderVariantKey key;
				key.model = model;
				key.layoutHash = layout.GetHash();
				key.featureFlags = CombineFeatures(AnalyzeVertexLayout(layout), model, false, false);   // no textures: mask 0

				if (GetShaderVariant(key, layout)) {       // (kept: they used to be compiled and thrown away)
					variantsCompiled++;
				}
				if (model == ShadingModel::Lit) {          // the blended twin (glass, fades)
					key.featureFlags = CombineFeatures(AnalyzeVertexLayout(layout), model, true, false);
					if (GetShaderVariant(key, layout)) variantsCompiled++;
				}
			}
		}

		LogInfo("Precompiled " + std::to_string(variantsCompiled) + " shader variants");
	}

	void ShaderCache::PrecompileVariantForMaterial(ShadingModel model) {
		VertexLayout layout = VertexLayout::CreateLit();
		layout.Finalize();

		ShaderVariantKey key;
		key.model = model;
		key.layoutHash = layout.GetHash();
		key.featureFlags = CombineFeatures(AnalyzeVertexLayout(layout), model, false, false);

		GetShaderVariant(key, layout);
	}

	// ========== CACHE MANAGEMENT ==========
	void ShaderCache::ClearCache() {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		m_VariantCache.clear();
		for (auto& program : m_ShadowCasterPrograms) program.reset();
		for (auto& dependencies : m_ShadowCasterDependencies) dependencies.clear();
		m_PostPrograms.clear();
		RetryGraphs([](const std::vector<std::string>&) { return true; });
		m_FallbackShaders.clear();
		m_FailedVariants.clear();
		m_FailedFallbacks.clear();
		m_Errors.clear();
		m_Stats.totalVariants = 0;

		LogInfo("Shader cache cleared");
	}

	void ShaderCache::PruneUnusedVariants() {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		if (m_VariantCache.size() <= m_Config.maxCachedVariants) {
			return; // No pruning needed
		}

		// Create vector of variants sorted by last usage
		std::vector<std::pair<ShaderVariantKey, size_t>> usageVector;
		for (const auto& [key, entry] : m_VariantCache) {
			usageVector.emplace_back(key, entry.lastUsedFrame);
		}

		// Sort by usage (oldest first)
		std::sort(usageVector.begin(), usageVector.end(),
			[](const auto& a, const auto& b) { return a.second < b.second; });

		// Remove least recently used variants
		size_t toRemove = m_VariantCache.size() - m_Config.maxCachedVariants;
		for (size_t i = 0; i < toRemove && i < usageVector.size(); ++i) {
			m_VariantCache.erase(usageVector[i].first);
			m_Stats.totalVariants--;
		}

		LogInfo("Pruned " + std::to_string(toRemove) + " shader variants from cache");
	}

	// ========== HOT RELOAD ==========
	void ShaderCache::EnableHotReload(bool enable) {
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		m_Config.enableHotReload = enable;
		if (enable) {
			// what was built before it was turned on is watched from now on
			for (const auto& [key, entry] : m_VariantCache) WatchFiles(entry.dependencies);
			for (const auto& dependencies : m_ShadowCasterDependencies) WatchFiles(dependencies);
			for (const auto& [name, entry] : m_PostPrograms) WatchFiles(entry.dependencies);
		}
		LogInfo("Hot reload " + std::string(enable ? "enabled" : "disabled"));
	}

	void ShaderCache::ReloadShader(const std::string& shaderPath) {
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		const std::string path = NormalizePath(shaderPath);
		auto dependsOn = [&path](const std::vector<std::string>& files) { return std::find(files.begin(), files.end(), path) != files.end(); };

		// The shaders about to be rebuilt forget their errors: the rebuild reports what still fails (so a failure that is still there is
		// reported again for this save, and one that was fixed goes away).
		{
			std::set<std::string> rebuilding;
			for (const auto& [key, entry] : m_VariantCache)
				if (dependsOn(entry.dependencies)) { rebuilding.insert(NormalizePath(entry.vsPath)); rebuilding.insert(NormalizePath(entry.psPath)); }
			for (const auto& [key, entry] : m_FailedVariants)
				if (dependsOn(entry.dependencies)) { rebuilding.insert(NormalizePath(entry.vsPath)); rebuilding.insert(NormalizePath(entry.psPath)); }
			for (size_t i = 0; i < kShadowCasterPrograms; ++i)
				if (m_ShadowCasterPrograms[i] && dependsOn(m_ShadowCasterDependencies[i]))
				{
					if (i == kTerrainPatchCaster || i == kTerrainPatchHoleCaster)
					{
						rebuilding.insert(NormalizePath(m_Config.shaderDirectory + "TerrainPatch.vs.hlsl"));
						if (i == kTerrainPatchHoleCaster) rebuilding.insert(NormalizePath(m_Config.shaderDirectory + "ShadowCaster.ps.hlsl"));
						continue;
					}
					rebuilding.insert(NormalizePath(m_Config.shaderDirectory + "ShadowCaster.vs.hlsl"));
					if (i >= 2) rebuilding.insert(NormalizePath(m_Config.shaderDirectory + "ShadowCaster.ps.hlsl"));
				}
			for (const auto& [name, entry] : m_PostPrograms)
				if (dependsOn(entry.dependencies)) { rebuilding.insert(NormalizePath(m_Config.shaderDirectory + "Fullscreen.vs.hlsl")); rebuilding.insert(NormalizePath(m_Config.shaderDirectory + name)); }
			for (auto it = m_Errors.begin(); it != m_Errors.end(); )
				it = rebuilding.count(it->second.error.file) ? m_Errors.erase(it) : std::next(it);
		}

		// Rebuild everything made from this file, now. One that does not compile keeps its old program (the error is in GetErrors()):
		// a typo in the middle of an edit must not make the objects that use it disappear.
		size_t rebuilt = 0, failed = 0;
		for (auto& [key, entry] : m_VariantCache) {
			if (!dependsOn(entry.dependencies)) continue;
			std::vector<std::string> dependencies;
			auto program = CreateShaderVariant(key, entry.layout, &dependencies);
			if (program) {
				entry.program = std::move(program);
				entry.dependencies = std::move(dependencies);
				++rebuilt;
				m_Stats.hotReloads++;
			}
			else {
				++failed;
				entry.dependencies = std::move(dependencies);      // (the files it was being made from are the ones to watch)
			}
		}
		for (size_t i = 0; i < kShadowCasterPrograms; ++i) {
			if (!m_ShadowCasterPrograms[i] || !dependsOn(m_ShadowCasterDependencies[i])) continue;
			std::vector<std::string> dependencies;
			if (auto program = BuildShadowCaster(i, &dependencies)) { m_ShadowCasterPrograms[i] = std::move(program); ++rebuilt; m_Stats.hotReloads++; }
			else ++failed;
			m_ShadowCasterDependencies[i] = std::move(dependencies);
		}
		for (auto& [name, entry] : m_PostPrograms) {
			if (!dependsOn(entry.dependencies)) continue;
			std::vector<std::string> dependencies;
			if (auto program = BuildPostProcess(name, &dependencies)) { entry.program = std::move(program); ++rebuilt; m_Stats.hotReloads++; }
			else ++failed;                                          // the old program stays
			entry.dependencies = std::move(dependencies);
		}
		RetryFailedVariants(dependsOn, rebuilt, failed);           // the ones that did not compile before may compile now
		RetryGraphs(dependsOn);
		m_FallbackShaders.clear();                                 // (only used after a failure: rebuilt from the files as they are, when needed)
		m_FailedFallbacks.clear();

		UpdateFileTimestamp(path);
		Log::Info("Shader", "Reloaded " + path + ": " + std::to_string(rebuilt) + " rebuilt" + (failed ? ", " + std::to_string(failed) + " failed (the old program stays)" : std::string()));
	}

	void ShaderCache::ReloadAllShaders() {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		m_Errors.clear();                                          // everything is rebuilt: the rebuild reports what still fails
		size_t rebuilt = 0, failed = 0;
		for (auto& [key, entry] : m_VariantCache) {
			std::vector<std::string> dependencies;
			if (auto program = CreateShaderVariant(key, entry.layout, &dependencies)) { entry.program = std::move(program); ++rebuilt; m_Stats.hotReloads++; }
			else ++failed;
			entry.dependencies = std::move(dependencies);
		}
		for (size_t i = 0; i < kShadowCasterPrograms; ++i) {
			if (!m_ShadowCasterPrograms[i]) continue;
			std::vector<std::string> dependencies;
			if (auto program = BuildShadowCaster(i, &dependencies)) { m_ShadowCasterPrograms[i] = std::move(program); ++rebuilt; m_Stats.hotReloads++; }
			else ++failed;
			m_ShadowCasterDependencies[i] = std::move(dependencies);
		}
		for (auto& [name, entry] : m_PostPrograms) {
			std::vector<std::string> dependencies;
			if (auto program = BuildPostProcess(name, &dependencies)) { entry.program = std::move(program); ++rebuilt; m_Stats.hotReloads++; }
			else ++failed;
			entry.dependencies = std::move(dependencies);
		}
		RetryFailedVariants([](const std::vector<std::string>&) { return true; }, rebuilt, failed);
		RetryGraphs([](const std::vector<std::string>&) { return true; });
		m_FallbackShaders.clear();
		m_FailedFallbacks.clear();

		// Update all file timestamps
		for (const auto& [path, _] : m_FileTimestamps) {
			UpdateFileTimestamp(path);
		}

		Log::Info("Shader", "Reloaded all shader variants (" + std::to_string(rebuilt) + " rebuilt" + (failed ? ", " + std::to_string(failed) + " failed (the old program stays)" : std::string()) + ")");
	}

	void ShaderCache::CheckForFileChanges() {
		std::vector<std::string> changedFiles;

		for (const auto& [filePath, storedTime] : m_FileTimestamps) {
			if (HasFileChanged(filePath)) {
				changedFiles.push_back(filePath);
			}
		}

		if (!changedFiles.empty()) {
			LogInfo("Hot reloading shaders due to file changes");
			for (const auto& file : changedFiles) {
				ReloadShader(file);
			}
		}
	}

	void ShaderCache::UpdateFileTimestamp(const std::string& filePath) {
		try {
			if (std::filesystem::exists(filePath)) {
				m_FileTimestamps[filePath] = GetFileModificationTime(filePath);
			}
		}
		catch (...) {
			// Ignore filesystem errors
		}
	}

	bool ShaderCache::HasFileChanged(const std::string& filePath) {
		try {
			if (!std::filesystem::exists(filePath)) {
				return false;
			}

			uint64_t currentTime = GetFileModificationTime(filePath);
			auto it = m_FileTimestamps.find(filePath);
			return it != m_FileTimestamps.end() && it->second != currentTime;
		}
		catch (...) {
			return false;
		}
	}
	std::pair<std::string, std::string> ShaderCache::GetShaderPaths(const ShaderVariantKey& key) {
		auto paths = GetShaderPaths(key.model);
		if (key.featureFlags & ShaderFeature::TerrainPatch) paths.first = m_Config.shaderDirectory + "TerrainPatch.vs.hlsl";
		if (key.featureFlags & ShaderFeature::TerrainCliff) paths.first = m_Config.shaderDirectory + "TerrainCliff.vs.hlsl";
		if (key.featureFlags & ShaderFeature::WaterWaves) paths.first = m_Config.shaderDirectory + "WaterWaves.vs.hlsl";
		if (key.featureFlags & ShaderFeature::Impostor) paths = { m_Config.shaderDirectory + "Impostor.vs.hlsl", m_Config.shaderDirectory + "Impostor.ps.hlsl" };
		if (key.featureFlags & ShaderFeature::ImpostorBake) paths.second = m_Config.shaderDirectory + "ImpostorBake.ps.hlsl";
		return paths;
	}

	std::pair<std::string, std::string> ShaderCache::GetShaderPaths(ShadingModel model) {
		// the file names live in ONE table (ShadingModels in MaterialTypes.cpp)
		const ShadingModelInfo& info = ShadingModels::Info(model);
		return { m_Config.shaderDirectory + info.vertexShader, m_Config.shaderDirectory + info.pixelShader };
	}

	std::string ShaderCache::LoadShaderSource(const std::string& path) {
		std::ifstream file(path);
		if (!file.is_open()) {
			return "";
		}

		std::stringstream buffer;
		buffer << file.rdbuf();
		return buffer.str();
	}

	uint64_t ShaderCache::GetFileModificationTime(const std::string& path) {
		try {
			auto ftime = std::filesystem::last_write_time(path);
			return std::chrono::duration_cast<std::chrono::milliseconds>(
				ftime.time_since_epoch()).count();
		}
		catch (...) {
			return 0;
		}
	}

	std::string ShaderCache::NormalizePath(const std::string& path)
	{
		return std::filesystem::path(path).lexically_normal().generic_string();
	}

	void ShaderCache::RetryFailedVariants(const std::function<bool(const std::vector<std::string>&)>& wanted, size_t& rebuilt, size_t& failed)
	{
		for (auto it = m_FailedVariants.begin(); it != m_FailedVariants.end(); ) {
			if (!wanted(it->second.dependencies)) { ++it; continue; }
			std::vector<std::string> dependencies;
			auto program = CreateShaderVariant(it->first, it->second.layout, &dependencies);
			if (!program) {
				it->second.dependencies = std::move(dependencies);
				++failed;
				++it;
				continue;
			}
			VariantEntry entry;
			entry.program = std::move(program);
			entry.lastUsedFrame = m_CurrentFrame;
			entry.layout = std::move(it->second.layout);
			entry.dependencies = std::move(dependencies);
			auto [vsPath, psPath] = GetShaderPaths(it->first);
			entry.vsPath = vsPath;
			entry.psPath = psPath;
			m_VariantCache[it->first] = std::move(entry);
			m_Stats.totalVariants++;
			m_Stats.hotReloads++;
			++rebuilt;
			it = m_FailedVariants.erase(it);
		}
	}

	void ShaderCache::WatchFiles(const std::vector<std::string>& files)
	{
		for (const std::string& file : files) {
			if (m_FileTimestamps.find(file) != m_FileTimestamps.end()) continue;
			UpdateFileTimestamp(file);
			if (m_FileTimestamps.find(file) == m_FileTimestamps.end())
				m_FileTimestamps[file] = 0;                    // not there (yet): creating it counts as a change
		}
	}

	void ShaderCache::CollectDependencies(const std::string& path, const std::string& source, std::vector<std::string>& out, int depth)
	{
		const std::string self = NormalizePath(path);
		if (std::find(out.begin(), out.end(), self) == out.end()) out.push_back(self);
		if (depth >= 8) return;                                   // a file that includes itself, or an absurd chain: stop

		const std::string directory = std::filesystem::path(path).parent_path().generic_string();
		for (const std::string& include : ShaderUtils::FindIncludes(source, directory)) {
			const std::string normalized = NormalizePath(include);
			if (std::find(out.begin(), out.end(), normalized) != out.end()) continue;
			CollectDependencies(include, LoadShaderSource(include), out, depth + 1);    // (a file that is missing is still watched: creating it reloads)
		}
	}

	void ShaderCache::RecordCompileResult(const std::string& file, const std::string& defines, bool ok, const std::string& message)
	{
		const std::string key = NormalizePath(file) + "#" + std::to_string(std::hash<std::string>{}(defines));
		if (ok) {
			m_Errors.erase(key);
			return;
		}
		ShaderCompileError error{ NormalizePath(file), message };
		// the same failure is reported once: another variant of the same file (the fallback, say) fails the same way
		const bool known = std::any_of(m_Errors.begin(), m_Errors.end(), [&](const auto& item) {
			return item.second.error.file == error.file && item.second.error.message == error.message; });
		m_Errors[key] = ErrorRecord{ error };
		if (known) return;
		LogError("Shader " + error.file + " does not compile: " + message);
		if (m_ErrorHandler) m_ErrorHandler(error);
	}

	void ShaderCache::SetErrorHandler(std::function<void(const ShaderCompileError&)> handler)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		m_ErrorHandler = std::move(handler);
	}

	std::vector<ShaderCompileError> ShaderCache::GetErrors() const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		std::vector<ShaderCompileError> out;
		out.reserve(m_Errors.size());
		for (const auto& [key, record] : m_Errors) out.push_back(record.error);
		std::sort(out.begin(), out.end(), [](const ShaderCompileError& a, const ShaderCompileError& b) { return a.file != b.file ? a.file < b.file : a.message < b.message; });
		out.erase(std::unique(out.begin(), out.end(), [](const ShaderCompileError& a, const ShaderCompileError& b) { return a.file == b.file && a.message == b.message; }), out.end());
		return out;                                              // (one line per distinct failure)
	}

	size_t ShaderCache::ErrorCount() const
	{
		return GetErrors().size();
	}

	std::string ShaderVariantKey::ToString() const {
		char hash[17];
		snprintf(hash, sizeof(hash), "%016llx", static_cast<unsigned long long>(layoutHash));
		return std::string(ShadingModels::Name(model)) + "_" + std::to_string(featureFlags) + "_t" + std::to_string(textureMask) + "_" + hash;
	}

	std::string ShaderCache::GetDebugInfo() const {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		std::ostringstream info;
		info << "=== Shader Cache Debug Info ===\n";
		info << "Initialized: " << (m_Initialized ? "Yes" : "No") << "\n";
		info << "Shader Directory: " << m_Config.shaderDirectory << "\n";
		info << "Hot Reload: " << (m_Config.enableHotReload ? "Enabled" : "Disabled") << "\n";
		info << "\n" << m_Stats.ToString();

		info << "\nBase Shaders (" << m_BaseShaders.size() << "):\n";
		for (const auto& [name, entry] : m_BaseShaders) {
			info << "  - " << name << "\n";
		}

		info << "\nCached Variants (" << m_VariantCache.size() << "):\n";
		for (const auto& [key, entry] : m_VariantCache) {
			info << "  - " << key.ToString() << " (Frame: " << entry.lastUsedFrame << ")\n";
		}

		return info.str();
	}

	void ShaderCache::LogError(const std::string& message) {
		Log::Error("Shader", message);
	}

	void ShaderCache::LogWarning(const std::string& message) {
		Log::Warning("Shader", message);
	}

	void ShaderCache::LogInfo(const std::string& message) {
		Log::Trace("Shader", message);         // the cache at work: detail (a reload says so with Log::Info)
	}

	namespace ShaderUtils {

		std::vector<std::string> FindIncludes(const std::string& source, const std::string& directory) {
			std::vector<std::string> found;
			size_t pos = 0;
			bool inBlockComment = false;
			while (pos < source.size()) {
				size_t end = source.find('\n', pos);
				if (end == std::string::npos) end = source.size();
				std::string line = source.substr(pos, end - pos);
				pos = end + 1;

				// leave out comments: /* ... */ (also across lines) and // to the end of the line
				std::string code;
				for (size_t i = 0; i < line.size(); ++i) {
					if (inBlockComment) {
						if (line.compare(i, 2, "*/") == 0) { inBlockComment = false; ++i; }
						continue;
					}
					if (line.compare(i, 2, "/*") == 0) { inBlockComment = true; ++i; continue; }
					if (line.compare(i, 2, "//") == 0) break;
					code += line[i];
				}

				size_t hash = code.find_first_not_of(" \t\r");
				if (hash == std::string::npos || code[hash] != '#') continue;
				size_t word = code.find_first_not_of(" \t", hash + 1);
				if (word == std::string::npos || code.compare(word, 7, "include") != 0) continue;
				size_t open = code.find_first_not_of(" \t", word + 7);
				if (open == std::string::npos || code[open] != '"') continue;               // <...> includes are the compiler's own
				size_t close = code.find('"', open + 1);
				if (close == std::string::npos) continue;
				const std::string name = code.substr(open + 1, close - open - 1);
				found.push_back(directory.empty() ? name : directory + "/" + name);
			}
			return found;
		}

		bool HasFeature(uint32_t flags, uint32_t feature) {
			return (flags & feature) != 0;
		}

		void SetFeature(uint32_t& flags, uint32_t feature, bool enabled) {
			if (enabled) {
				flags |= feature;
			}
			else {
				flags &= ~feature;
			}
		}

		std::string FeaturesToString(uint32_t flags) {
			std::vector<std::string> featureNames;


			if (HasFeature(flags, ShaderFeature::HasTexCoords)) featureNames.push_back("TexCoords");
			if (HasFeature(flags, ShaderFeature::HasNormals)) featureNames.push_back("Normals");
			if (HasFeature(flags, ShaderFeature::HasTangents)) featureNames.push_back("Tangents");
			if (HasFeature(flags, ShaderFeature::HasVertexColors)) featureNames.push_back("VertexColors");
			if (HasFeature(flags, ShaderFeature::HasSkinning)) featureNames.push_back("Skinning");
			if (HasFeature(flags, ShaderFeature::HasSecondTexCoords)) featureNames.push_back("SecondUV");

			if (HasFeature(flags, ShaderFeature::Shadows)) featureNames.push_back("Shadows");
			if (HasFeature(flags, ShaderFeature::AlphaTest)) featureNames.push_back("AlphaTest");
			if (HasFeature(flags, ShaderFeature::Blended)) featureNames.push_back("Blended");
			if (HasFeature(flags, ShaderFeature::TerrainPatch)) featureNames.push_back("TerrainPatch");
			if (HasFeature(flags, ShaderFeature::AmbientTarget)) featureNames.push_back("AmbientTarget");
			if (HasFeature(flags, ShaderFeature::SolidPart)) featureNames.push_back("SolidPart");
			if (HasFeature(flags, ShaderFeature::WaterRipples)) featureNames.push_back("WaterRipples");
			if (HasFeature(flags, ShaderFeature::WaterWaves)) featureNames.push_back("WaterWaves");

			if (featureNames.empty()) {
				return "None";
			}

			std::string result;
			for (size_t i = 0; i < featureNames.size(); ++i) {
				if (i > 0) result += ", ";
				result += featureNames[i];
			}
			return result;
		}
	}



}