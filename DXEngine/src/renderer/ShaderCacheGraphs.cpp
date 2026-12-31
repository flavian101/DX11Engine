// ShaderCacheGraphs.cpp: the variants of ShaderCache whose material has a graph (resources/material/graph).
//
// Such a variant is the usual one with the graph's text before its pixel shader (surface.hlsli calls it). The vertex shader is the usual one, too: a
// graph moves nothing. When the graph's text changes, a new pixel shader is made; until it is there, and when it does not compile, the
// last one that did stays. With ShaderCacheConfig::compileAside a worker makes it and Update() puts it in its place between two frames: one at a time
// per variant, so of the versions that come while it works only the last is made.
#include "dxpch.h"
#include "ShaderCache.h"
#include "core/Log.h"
#include "resources/material/graph/MaterialGraphAsset.h"
#include "resources/material/graph/MaterialGraphNodes.h"

namespace DXEngine
{
	namespace
	{
		uint64_t PicturesRead(const MaterialGraphCode& code)
		{
			uint64_t mask = 0;
			for (int i = 0; i < MaterialGraph::kPictures; ++i)
			{
				if (code.pictures & (1u << i)) mask |= MaterialSlots::MaskBit(GraphPictureSlot(i, false));
				if (code.pictures & (1u << (MaterialGraph::kPictures + i))) mask |= MaterialSlots::MaskBit(GraphPictureSlot(i, true));
			}
			return mask;
		}
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GraphVariant(const ShaderVariantKey& base, const VertexLayout& layout, const Material& material)
	{
		const std::shared_ptr<const MaterialGraphAsset>& graph = material.GetGraph();
		GraphKey key{ base, graph->Id() };
		key.variant.textureMask |= material.GetTextureMask() & PicturesRead(graph->Code());
		return GraphProgram(key, graph, graph->Code().text, [&]
		{
			ShaderRecipe recipe;
			std::tie(recipe.vertexShader, recipe.pixelShader) = GetShaderPaths(base);
			recipe.defines = GenerateDefinesString(key.variant.featureFlags, key.variant.textureMask, layout);
			// (the vertex shader is that of the material without its graph: often there already, for that one is what stands in)
			if (const auto plain = m_VariantCache.find(base); plain != m_VariantCache.end() && plain->second.program) recipe.ready = plain->second.program->ShareVertexShader();
			return recipe;
		});
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GraphCaster(const VertexLayout& layout, const Material& cutout, bool motion)
	{
		const std::shared_ptr<const MaterialGraphAsset>& graph = cutout.GetGraph();
		const bool uv = layout.HasAttribute(RHI::VertexAttributeType::TexCoord0), skinned = layout.HasAttribute(RHI::VertexAttributeType::BlendWeights);
		GraphKey key;
		key.graph = graph->Id();
		key.variant.featureFlags = kGraphCaster | (skinned ? kGraphCasterSkinned : 0u) | (uv ? kGraphCasterUV : 0u) | (motion ? kGraphCasterMotion : 0u);
		key.variant.textureMask = cutout.GetTextureMask() & (PicturesRead(graph->Code()) | MaterialSlots::MaskBit(TextureSlot::Diffuse) | MaterialSlots::MaskBit(TextureSlot::Opacity));
		return GraphProgram(key, graph, graph->Code().opacityText, [&]
		{
			ShaderRecipe recipe;
			recipe.vertexShader = m_Config.shaderDirectory + "ShadowCaster.vs.hlsl";
			recipe.pixelShader = m_Config.shaderDirectory + "ShadowCaster.ps.hlsl";
			recipe.defines = std::string("#define SHADOW_ALPHA_TEST 1\n#define SHADOW_GRAPH 1\n") + (motion ? "#define MOTION_VECTORS 1\n" : "")
			               + (skinned ? "#define HAS_SKINNING_ATTRIBUTES 1\n" : "") + (uv ? "#define HAS_TEXCOORDS_ATTRIBUTE 1\n" : "")
			               + MaterialSlots::GenerateTextureDefines(key.variant.textureMask);
			recipe.depthOnly = !motion;
			return recipe;
		});
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GraphProgram(const GraphKey& key, const std::shared_ptr<const MaterialGraphAsset>& graph, const std::string& code, const std::function<ShaderRecipe()>& make)
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		auto it = m_Graphs.find(key);
		if (it != m_Graphs.end() && it->second.job)
		{
			if (!m_CanWait) it->second.job->canWait = false;
			// (when it is ready the next version is asked for)
			if (!Waits()) { ++m_Unanswered; return it->second.program; }
			it->second.job->Wait();
			--m_Making;
			FinishGraphJob(key, it->second);
		}
		if (it != m_Graphs.end() && (it->second.asked == graph->CodeVersion() || code.empty())) return it->second.program;      // (nothing to make: what is wrong is said by the graph)
		if (code.empty()) return nullptr;

		if (it == m_Graphs.end())                           // a picture was put in or taken out: what was drawn without it stays until this one is ready
		{
			GraphEntry entry;
			for (const auto& [other, was] : m_Graphs)
			{
				GraphKey same = other;
				same.variant.textureMask = key.variant.textureMask;
				if (same == key && was.program) { entry.program = was.program; break; }
			}
			it = m_Graphs.emplace(key, std::move(entry)).first;
		}
		GraphEntry& entry = it->second;
		entry.graph = graph;
		entry.asked = graph->CodeVersion();
		ShaderRecipe recipe = make();
		if (entry.vertexShader && !recipe.ready) recipe.ready = entry.vertexShader;
		recipe.graph = code;
		entry.job = Order(std::move(recipe), false);
		if (Waits()) FinishGraphJob(key, entry);
		else ++m_Unanswered;
		return entry.program;
	}

	// With the lock held; the job is done.
	void ShaderCache::FinishGraphJob(const GraphKey& key, GraphEntry& entry)
	{
		const std::shared_ptr<ShaderMaking> job = std::move(entry.job);
		entry.job.reset();
		// What the compiler says of the pixel shader is about the graph; what else there is to say (a file that is not there) is as with any other.
		std::string message;
		if (!job->said.empty() && job->said.back().compiled && job->said.back().file == job->recipe.pixelShader)
		{
			message = std::move(job->said.back().message);
			job->said.pop_back();
		}
		TakeOver(*job, entry.dependencies);
		if (job->vertexShader) entry.vertexShader = job->vertexShader;

		const std::shared_ptr<const MaterialGraphAsset> graph = entry.graph.lock();
		const std::string file = graph ? graph->File().empty() ? "a material graph" : graph->File() : std::string();
		const std::string variant = key.variant.ToString() + std::to_string(key.graph);
		if (job->program)
		{
			if (entry.program) m_Replaced = true;
			entry.program = job->program;
			++m_GraphGeneration;
			++m_Placed;
			if (!(key.variant.featureFlags & kGraphCaster)) m_GraphProblems.erase(key.graph);
			if (graph) RecordCompileResult(file, variant, true, {});
			return;
		}
		m_Stats.compilationFailures++;
		if (!graph) return;                                       // (nobody has it any more)
		if (message.empty()) return;                              // (said already)
		std::vector<GraphProblem> problems = GraphCompileProblems(message);
		std::string text;
		for (const GraphProblem& problem : problems)
		{
			const GraphNode* node = problem.node ? graph->Graph().Find(problem.node) : nullptr;
			text += (text.empty() ? "" : "\n") + (node ? "the node '" + node->Label() + "': " : std::string()) + problem.text;
		}
		m_GraphProblems[key.graph] = std::move(problems);
		RecordCompileResult(file, variant, false, text);
	}

	void ShaderCache::ForgetGraphs()
	{
		if (m_CurrentFrame % 240 != 0) return;
		// graphs that nothing has any more
		for (auto it = m_Graphs.begin(); it != m_Graphs.end(); )
		{
			if (!it->second.graph.expired() || it->second.job) { ++it; continue; }
			m_GraphProblems.erase(it->first.graph);
			m_Replaced = true;
			it = m_Graphs.erase(it);
		}
	}

	void ShaderCache::RetryGraphs(const std::function<bool(const std::vector<std::string>&)>& wanted)
	{
		for (auto& [key, entry] : m_Graphs)
			if (wanted(entry.dependencies)) { entry.asked = 0; entry.vertexShader.reset(); }      // made again when it is drawn next; what there is stays until then
	}

	std::vector<GraphProblem> ShaderCache::GetGraphProblems(uint64_t graph) const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		const auto it = m_GraphProblems.find(graph);
		return it == m_GraphProblems.end() ? std::vector<GraphProblem>() : it->second;
	}

	bool ShaderCache::IsMakingGraph(uint64_t graph) const
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		return std::any_of(m_Graphs.begin(), m_Graphs.end(), [&](const auto& item) { return item.first.graph == graph && item.second.job; });
	}
}
