#include "dxpch.h"
#include "core/Log.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
#include "assets/EngineRoot.h"
#include "ShaderCache.h"
#include <bit>
#include <filesystem>
#include <thread>


namespace DXEngine
{
	namespace
	{
		// a material that has no graph (any more) may still have pictures that were chosen for one: they make no variants
		constexpr uint64_t kGraphPictures = 0xFFull << static_cast<uint32_t>(TextureSlot::GraphColor0);
		static_assert(static_cast<uint32_t>(TextureSlot::GraphData3) - static_cast<uint32_t>(TextureSlot::GraphColor0) == 7);

		// What a variant may differ in from the one it stands in for while that is being made (Nearest): how its surface looks, never what is
		// bound to it or where its points are. The first ones either way; the second ones it may lack, but not have.
		constexpr uint32_t kEitherWay = ShaderFeature::Blended | ShaderFeature::Fades | ShaderFeature::FadesWhole | ShaderFeature::FadesCutout | ShaderFeature::AmbientTarget;
		constexpr uint32_t kMayLack = ShaderFeature::WaterRipples | ShaderFeature::GivesWay;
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

		m_Queue = std::make_shared<ShaderQueue>();
		m_Initialized = true;
		LogInfo("ShaderCache initialized successfully");
		return true;
	}

	void ShaderCache::Shutdown()
	{
		if (!m_Initialized) return;

		m_Queue->Clear();
		m_Workers.reset();                                          // (what they are making uses the device: that is waited for)

		std::lock_guard<std::mutex> lock(m_CacheMutex);

		m_VariantCache.clear();
		m_FallbackShaders.clear();
		m_Casters = {};
		m_PostPrograms.clear();
		m_Graphs.clear();
		m_GraphProblems.clear();
		m_Making = 0;
		m_FileTimestamps.clear();

		m_Initialized = false;
		LogInfo("ShaderCache: Shutdown complete");
	}
	
	void ShaderCache::Update()
	{
		if (!m_Initialized)
			return;

		{
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			m_CurrentFrame++;
			PlaceWhatIsDone();
			ForgetGraphs();
		}

		// with hot reload on, look at the files' modification times now and then (not every frame: it is a system call per file)
		const size_t every = std::max<size_t>(1, m_Config.hotReloadCheckFrames);
		if (m_Config.enableHotReload && (m_CurrentFrame % every == 0)) {
			CheckForFileChanges();
		}
	}

	// ========== MADE ASIDE ==========
	std::shared_ptr<ShaderMaking> ShaderCache::Order(ShaderRecipe recipe, bool again)
	{
		const auto job = std::make_shared<ShaderMaking>();
		job->recipe = std::move(recipe);
		job->again = again;
		job->canWait = m_CanWait;
		job->debug = m_Config.enableDebugInfo;
		job->optimize = m_Config.enableOptimization;
		if (Waits())
		{
			const LoadProgress::Scope loading("preparing the shaders");
			++m_Stats.waitedFor;
			job->Make(*m_Device);
			return job;
		}
		// Of a low priority: the frames go on beside them. Two fewer than the machine has, for the same reason.
		if (!m_Workers) m_Workers = std::make_unique<JobSystem>(std::max(3u, std::thread::hardware_concurrency()) - 2u, true);
		++m_Making;
		m_Queue->Add(job);
		m_Workers->Submit([device = m_Device, queue = m_Queue] { if (const auto next = queue->Next()) next->Make(*device); });
		return job;
	}

	void ShaderCache::Begin(Entry& entry, bool again)
	{
		if (again) ++m_Reload.left;
		entry.stale = false;
		entry.job = Order(entry.recipe, again);
		if (Waits()) Place(entry);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::ProgramOf(Entry& entry)
	{
		entry.lastUsedFrame = m_CurrentFrame;
		if (entry.program || entry.failed) return entry.program;
		if (entry.job && !m_CanWait) entry.job->canWait = false;
		if (!entry.job) Begin(entry, false);
		else if (Waits())
		{
			++m_Stats.waitedFor;
			entry.job->Wait();
			--m_Making;
			Place(entry);
		}
		if (!entry.program && entry.job) ++m_Unanswered;
		return entry.program;
	}

	void ShaderCache::TakeOver(ShaderMaking& job, std::vector<std::string>& dependencies)
	{
		dependencies.clear();
		for (ShaderMaking::File& file : job.files) {
			m_FileTimestamps.try_emplace(file.path, file.time);          // (looked at only when hot reload is on. 0, not there: creating it counts as a change)
			dependencies.push_back(std::move(file.path));
		}
		for (const ShaderMaking::Said& said : job.said) RecordCompileResult(said.file, said.defines, said.ok, said.message);
	}

	void ShaderCache::Place(Entry& entry)
	{
		const std::shared_ptr<ShaderMaking> job = std::move(entry.job);
		entry.job.reset();
		TakeOver(*job, entry.dependencies);
		const std::string what = job->recipe.pixelShader.empty() ? job->recipe.vertexShader : job->recipe.pixelShader;
		if (job->program)
		{
			if (entry.program) m_Replaced = true;
			else if (entry.kind == Kind::Variant) m_Stats.totalVariants++;
			entry.program = job->program;
			entry.failed = false;
			entry.nearest.reset();
			++m_Placed;
			LogInfo("Made a program of " + what);
		}
		else
		{
			// One that was drawing goes on: a typo in the middle of an edit must not make the objects that use it disappear.
			entry.failed = !entry.program;
			if (!job->again && entry.kind == Kind::Variant) m_Stats.compilationFailures++;
			if (job->said.empty()) LogError("Failed to create a shader program of " + what);
		}
		if (job->again) ReloadCounted(job->program != nullptr);
		if (entry.stale) Begin(entry, true);
	}

	void ShaderCache::ForEachEntry(const std::function<void(Entry&)>& use)
	{
		for (auto& [key, entry] : m_VariantCache) use(entry);
		for (Entry& entry : m_Casters) if (!entry.recipe.Empty()) use(entry);
		for (auto& [name, entry] : m_PostPrograms) use(entry);
	}

	void ShaderCache::PlaceWhatIsDone()
	{
		if (m_Making == 0) return;
		const auto place = [this](Entry& entry) { if (entry.job && entry.job->done) { --m_Making; Place(entry); } };
		ForEachEntry(place);
		for (auto& [model, entry] : m_FallbackShaders) place(entry);
		for (auto& [key, entry] : m_Graphs) if (entry.job && entry.job->done) { --m_Making; FinishGraphJob(key, entry); }
	}

	size_t ShaderCache::Making() const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		return m_Making;
	}

	uint64_t ShaderCache::Unanswered() const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		return m_Unanswered;
	}

	bool ShaderCache::IsMaking(const std::string& pixelShaderFile) const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		const auto it = m_PostPrograms.find(pixelShaderFile);
		return it != m_PostPrograms.end() && it->second.job && !it->second.program;
	}

	void ShaderCache::Ahead(const std::function<void()>& ask, bool canWait)
	{
		const bool ahead = std::exchange(m_Ahead, true), could = std::exchange(m_CanWait, canWait);
		ask();
		m_Ahead = ahead;
		m_CanWait = could;
	}

	size_t ShaderCache::Awaited()
	{
		size_t count = 0;
		const auto look = [&](const auto& entry) { count += entry.job && !entry.job->canWait; };
		ForEachEntry(look);
		for (const auto& [model, entry] : m_FallbackShaders) look(entry);
		for (const auto& [key, entry] : m_Graphs) look(entry);
		return count;
	}

	void ShaderCache::Finish()
	{
		size_t left = 0;
		{
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			left = Awaited();
		}
		size_t most = left;
		if (left == 0) return;
		const LoadProgress::Scope loading("preparing the shaders");
		for (int i = 0; left > 0; ++i)
		{
			if (i % 10 == 0) LoadProgress::Report("preparing the shaders", most - left, most);       // (that also keeps the window answering)
			std::this_thread::sleep_for(std::chrono::milliseconds(3));
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			PlaceWhatIsDone();
			left = Awaited();
			most = std::max(most, left);
		}
	}

	// While a variant is being made, the most alike of those that are ready: the same model on the same kind of mesh, with some of its textures. A thing
	// that gets one more texture or starts to fade is drawn as it was before for these moments. Null: there is none.
	std::shared_ptr<ShaderProgram> ShaderCache::Nearest(const ShaderVariantKey& key, Entry& entry)
	{
		if (entry.nearestOf == m_Placed) return entry.nearest;       // (asked for every draw)
		entry.nearestOf = m_Placed;
		entry.nearest.reset();
		if (key.featureFlags & (ShaderFeature::Impostor | ShaderFeature::ImpostorBake)) return nullptr;
		int best = INT_MIN;
		for (const auto& [other, candidate] : m_VariantCache)
		{
			if (!candidate.program || other.model != key.model || other.layoutHash != key.layoutHash || (other.textureMask & ~key.textureMask) != 0) continue;
			const uint32_t differs = other.featureFlags ^ key.featureFlags;
			if ((differs & ~(kEitherWay | kMayLack)) != 0 || (other.featureFlags & differs & kMayLack) != 0) continue;
			const int score = -8 * std::popcount(other.textureMask ^ key.textureMask) - std::popcount(differs);
			if (score <= best) continue;
			best = score;
			entry.nearest = candidate.program;
		}
		return entry.nearest;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetShaderForMaterial(const VertexLayout& layout, const Material* material, uint32_t passFeatures)
	{
		if (!m_Initialized) {
			LogError("ShaderCache not initialized");
			return nullptr;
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

		bool broken = false;
		auto program = Variant(key, layout, broken);
		return broken ? GetFallbackShader(material->GetShadingModel()) : program;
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
		Entry& entry = m_Casters[index];
		if (entry.recipe.Empty()) entry.recipe = CasterRecipe(index);
		return ProgramOf(entry);
	}

	ShaderRecipe ShaderCache::CasterRecipe(size_t index) const
	{
		ShaderRecipe recipe;
		recipe.depthOnly = true;
		if (index == kTerrainPatchCaster || index == kTerrainPatchHoleCaster)
		{
			// the GPU terrain: its own vertex shader, the position alone; with holes also the cell, and a pixel shader that leaves them out
			const bool holes = index == kTerrainPatchHoleCaster;
			recipe.defines = std::string("#define TERRAIN_PATCH 1\n#define TERRAIN_PATCH_DEPTH_ONLY 1\n") + (holes ? "#define TERRAIN_PATCH_HOLES 1\n" : "");
			recipe.vertexShader = m_Config.shaderDirectory + "TerrainPatch.vs.hlsl";
			if (holes) recipe.pixelShader = m_Config.shaderDirectory + "ShadowCaster.ps.hlsl";
			return recipe;
		}

		// the variant number says everything (ShadowCasterVariant): solid 0 / 1, cut-out 2 + skinned + 2 * pictures
		const bool motion = index >= kFirstMotionProgram;
		if (motion) index -= kFirstMotionProgram;
		const bool cutout  = index >= 2;
		const bool skinned = cutout ? ((index - 2) & 1) != 0 : index == 1;
		const uint32_t pictures = cutout ? static_cast<uint32_t>((index - 2) >> 1) : 0;

		std::string& defines = recipe.defines;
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
		recipe.vertexShader = m_Config.shaderDirectory + "ShadowCaster.vs.hlsl";
		if (cutout || motion) recipe.pixelShader = m_Config.shaderDirectory + "ShadowCaster.ps.hlsl";     // only a cut-out has one, or what writes the motion
		recipe.depthOnly = !motion;
		return recipe;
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
		const auto it = m_PostPrograms.find(pixelShaderFile);
		if (it != m_PostPrograms.end()) return ProgramOf(it->second);
		Entry& entry = m_PostPrograms[pixelShaderFile];
		entry.recipe.vertexShader = m_Config.shaderDirectory + VertexShaderOfPostProgram(pixelShaderFile);
		entry.recipe.pixelShader = m_Config.shaderDirectory + pixelShaderFile;
		return ProgramOf(entry);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetShaderVariant(const ShaderVariantKey& key, const VertexLayout& layout)
	{
		bool broken = false;
		return Variant(key, layout, broken);
	}

	std::shared_ptr<ShaderProgram> ShaderCache::Variant(const ShaderVariantKey& key, const VertexLayout& layout, bool& broken)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto it = m_VariantCache.find(key);
		if (it == m_VariantCache.end())
		{
			m_Stats.cacheMisses++;
			it = m_VariantCache.try_emplace(key).first;
			it->second.kind = Kind::Variant;
			it->second.recipe = VariantRecipe(key, layout);
		}
		else if (it->second.program) m_Stats.cacheHits++;

		std::shared_ptr<ShaderProgram> program = ProgramOf(it->second);
		broken = it->second.failed;
		return program || broken ? program : Nearest(key, it->second);
	}

	ShaderRecipe ShaderCache::VariantRecipe(const ShaderVariantKey& key, const VertexLayout& layout)
	{
		ShaderRecipe recipe;
		std::tie(recipe.vertexShader, recipe.pixelShader) = GetShaderPaths(key);
		recipe.standInVertexShader = m_Config.shaderDirectory + m_Config.fallbackVertexShader;
		recipe.standInPixelShader = m_Config.shaderDirectory + m_Config.fallbackPixelShader;
		recipe.defines = GenerateDefinesString(key.featureFlags, key.textureMask, layout);
		return recipe;
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GetFallbackShader(ShadingModel model)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		Entry& entry = m_FallbackShaders[model];
		if (entry.recipe.Empty())
		{
			// a minimal one, for what every mesh has
			VertexLayout layout;
			layout.Position();
			layout.Normal();
			if (model != ShadingModel::Sky) layout.TexCoord(0);
			layout.Finalize();

			ShaderVariantKey key;
			key.model = model;
			key.layoutHash = layout.GetHash();
			key.featureFlags = AnalyzeVertexLayout(layout);
			entry.kind = Kind::Fallback;
			entry.recipe = VariantRecipe(key, layout);
		}
		return ProgramOf(entry);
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

	// ========== CACHE MANAGEMENT ==========
	void ShaderCache::ClearCache() {
		std::lock_guard<std::mutex> lock(m_CacheMutex);

		m_VariantCache.clear();                                    // (what is being made for them comes to nothing)
		m_Queue->Clear();
		m_Casters = {};
		m_PostPrograms.clear();
		m_FallbackShaders.clear();
		RetryGraphs([](const std::vector<std::string>&) { return true; });
		m_Making = std::count_if(m_Graphs.begin(), m_Graphs.end(), [](const auto& item) { return item.second.job != nullptr; });
		m_Reload = {};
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
			if (entry.program && !entry.job) usageVector.emplace_back(key, entry.lastUsedFrame);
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
		LogInfo("Hot reload " + std::string(enable ? "enabled" : "disabled"));
	}

	void ShaderCache::ReloadShader(const std::string& shaderPath) {
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		const std::string path = ShaderFiles::Normalize(shaderPath);
		if (const uint64_t time = ShaderFiles::TimeOf(path)) m_FileTimestamps[path] = time;
		Reload([&path](const std::vector<std::string>& files) { return std::find(files.begin(), files.end(), path) != files.end(); }, path);
	}

	void ShaderCache::ReloadAllShaders() {
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		m_Errors.clear();
		for (auto& [path, time] : m_FileTimestamps)
			if (const uint64_t now = ShaderFiles::TimeOf(path)) time = now;
		Reload([](const std::vector<std::string>&) { return true; }, "all shaders");
	}

	void ShaderCache::Reload(const std::function<bool(const std::vector<std::string>&)>& wanted, const std::string& what)
	{
		// The shaders about to be made again forget their errors: making them reports what still fails (so a failure that is still there is
		// reported again for this save, and one that was fixed goes away).
		std::set<std::string> files;
		ForEachEntry([&](Entry& entry) {
			if (!wanted(entry.dependencies)) return;
			files.insert(ShaderFiles::Normalize(entry.recipe.vertexShader));
			if (!entry.recipe.pixelShader.empty()) files.insert(ShaderFiles::Normalize(entry.recipe.pixelShader));
		});
		std::erase_if(m_Errors, [&](const auto& item) { return files.contains(item.second.error.file); });

		m_Reload.what = what;
		++m_Reload.left;                                           // (this loop: the message comes once, at the end)
		ForEachEntry([&](Entry& entry) {
			if (entry.job) entry.stale = entry.stale || entry.dependencies.empty() || wanted(entry.dependencies);      // (it may have been read already)
			else if (wanted(entry.dependencies)) Begin(entry, true);
		});
		RetryGraphs(wanted);
		std::erase_if(m_FallbackShaders, [](const auto& item) { return !item.second.job; });       // (only used after a failure: made of the files as they are, when needed)
		for (auto& [model, entry] : m_FallbackShaders) entry.stale = true;
		if (--m_Reload.left == 0) ReloadCounted({});
	}

	// One of a reload is made, or could not be; the last one: a line in the log.
	void ShaderCache::ReloadCounted(std::optional<bool> made)
	{
		if (made)
		{
			if (*made) { ++m_Reload.made; m_Stats.hotReloads++; }
			else ++m_Reload.failed;
			if (--m_Reload.left > 0) return;
		}
		Log::Info("Shader", "Reloaded " + (m_Reload.what.empty() ? "a shader" : m_Reload.what) + ": " + std::to_string(m_Reload.made) + " rebuilt"
			+ (m_Reload.failed ? ", " + std::to_string(m_Reload.failed) + " failed (the old program stays)" : std::string()));
		m_Reload = {};
	}

	void ShaderCache::CheckForFileChanges() {
		std::vector<std::string> changedFiles;
		for (const auto& [filePath, storedTime] : m_FileTimestamps) {
			const uint64_t now = ShaderFiles::TimeOf(filePath);
			if (now != 0 && now != storedTime) changedFiles.push_back(filePath);
		}
		for (const auto& file : changedFiles) ReloadShader(file);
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

	void ShaderCache::RecordCompileResult(const std::string& file, const std::string& defines, bool ok, const std::string& message)
	{
		const std::string key = ShaderFiles::Normalize(file) + "#" + std::to_string(std::hash<std::string>{}(defines));
		if (ok) {
			m_Errors.erase(key);
			return;
		}
		ShaderCompileError error{ ShaderFiles::Normalize(file), message };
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