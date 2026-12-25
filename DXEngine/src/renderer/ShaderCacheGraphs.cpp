// ShaderCacheGraphs.cpp: the variants of ShaderCache whose material has a graph (resources/material/graph).
//
// Such a variant is the usual one with the graph's text before its pixel shader (surface.hlsli calls it). The vertex shader is the usual one, too: a
// graph moves nothing. When the graph's text changes, a new pixel shader is made; until it is there, and when it does not compile, the
// last one that did stays. In an editor (ShaderCacheConfig::compileGraphsAside) a worker makes it and Update() puts it in its place between two frames:
// one at a time per variant, so of the versions that come while it works only the last is made.
#include "dxpch.h"
#include "ShaderCache.h"
#include "core/JobSystem.h"
#include "core/LoadProgress.h"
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
			GraphParts parts;
			const auto [vsPath, psPath] = GetShaderPaths(base);
			parts.pixelShader = psPath;
			parts.vertexShader = vsPath;
			parts.defines = GenerateDefinesString(key.variant.featureFlags, key.variant.textureMask, layout);
			// Aside, what stands in meanwhile is the material without its graph: its vertex shader is the one that is needed.
			if (m_Config.compileGraphsAside)
				if (const auto plain = GetShaderVariant(base, layout)) parts.readyVertexShader = plain->ShareVertexShader();
			return parts;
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
			GraphParts parts;
			parts.pixelShader = m_Config.shaderDirectory + "ShadowCaster.ps.hlsl";
			parts.vertexShader = m_Config.shaderDirectory + "ShadowCaster.vs.hlsl";
			parts.defines = std::string("#define SHADOW_ALPHA_TEST 1\n#define SHADOW_GRAPH 1\n") + (motion ? "#define MOTION_VECTORS 1\n" : "")
			              + (skinned ? "#define HAS_SKINNING_ATTRIBUTES 1\n" : "") + (uv ? "#define HAS_TEXCOORDS_ATTRIBUTE 1\n" : "")
			              + MaterialSlots::GenerateTextureDefines(key.variant.textureMask);
			return parts;
		});
	}

	std::shared_ptr<ShaderProgram> ShaderCache::GraphProgram(const GraphKey& key, const std::shared_ptr<const MaterialGraphAsset>& graph, const std::string& code, const std::function<GraphParts()>& make)
	{
		{
			std::lock_guard<std::mutex> lock(m_CacheMutex);
			const auto it = m_Graphs.find(key);
			// nothing new; or something is made already (when it is ready the next version is asked for); or there is nothing to make (what is wrong is said by the graph)
			if (it != m_Graphs.end() && (it->second.asked == graph->CodeVersion() || it->second.job || code.empty())) return it->second.program;
			if (code.empty()) return nullptr;
		}
		const GraphParts parts = make();                    // (may ask for the plain variant: not with the lock held)

		std::lock_guard<std::mutex> lock(m_CacheMutex);
		if (!m_Graphs.contains(key))                        // a picture was put in or taken out: what was drawn without it stays until this one is ready
			for (const auto& [other, was] : m_Graphs)
			{
				GraphKey same = other;
				same.variant.textureMask = key.variant.textureMask;
				if (same == key && was.program) { std::shared_ptr<ShaderProgram> program = was.program; m_Graphs[key].program = std::move(program); break; }
			}
		GraphEntry& entry = m_Graphs[key];
		entry.graph = graph;
		entry.asked = graph->CodeVersion();
		entry.dependencies.clear();
		if (parts.readyVertexShader)
		{
			entry.vertexShader = parts.readyVertexShader;
			CollectDependencies(parts.vertexShader, LoadShaderSource(parts.vertexShader), entry.dependencies, 0);
		}
		else if (!entry.vertexShader) entry.vertexShader = CompileShaderFromFile(parts.vertexShader, RHI::ShaderStage::Vertex, parts.defines, &entry.dependencies);
		else CollectDependencies(parts.vertexShader, LoadShaderSource(parts.vertexShader), entry.dependencies, 0);

		const std::string source = LoadShaderSource(parts.pixelShader);
		CollectDependencies(parts.pixelShader, source, entry.dependencies, 0);
		CollectDependencies(parts.pixelShader, code, entry.dependencies, 0);       // (the graph's own include)
		WatchFiles(entry.dependencies);
		if (!entry.vertexShader || source.empty()) return entry.program;           // (said already, by the variant without the graph)

		const auto job = std::make_shared<GraphJob>();
		job->version = entry.asked;
		// (the graph's lines have a file name of their own: the shader's gets its back)
		job->desc = DescribeShader(parts.pixelShader, RHI::ShaderStage::Pixel,
			MaterialSlots::GenerateHlslDeclarations() + parts.defines + code + "\n#line 1 \"" + parts.pixelShader + "\"\n" + source);
		entry.job = job;
		const auto work = [job, device = m_Device]
		{
			job->desc.errorOutput = &job->message;
			try { job->shader = device->CreateShader(job->desc); }
			catch (const std::exception& e) { if (job->message.empty()) job->message = e.what(); }
			job->done = true;
			job->done.notify_all();
		};
		if (m_Config.compileGraphsAside)
		{
			++m_GraphJobs;
			JobSystem::Background().Submit(work);
			return entry.program;
		}
		{
			const LoadProgress::Scope loading("preparing the shaders");
			work();
		}
		FinishGraphJob(key, entry);
		return entry.program;
	}

	// With the lock held; the job is done.
	void ShaderCache::FinishGraphJob(const GraphKey& key, GraphEntry& entry)
	{
		const std::shared_ptr<GraphJob> job = std::move(entry.job);
		entry.job.reset();
		const std::shared_ptr<const MaterialGraphAsset> graph = entry.graph.lock();
		const std::string file = graph ? graph->File().empty() ? "a material graph" : graph->File() : std::string();
		const std::string variant = key.variant.ToString() + std::to_string(key.graph);
		if (job->shader)
		{
			const bool caster = (key.variant.featureFlags & kGraphCaster) != 0, motion = (key.variant.featureFlags & kGraphCasterMotion) != 0;
			auto program = caster && !motion ? ShaderProgram::CreateDepthOnly(entry.vertexShader, job->shader) : std::make_shared<ShaderProgram>(entry.vertexShader, job->shader);
			if (program && program->IsValid())
			{
				if (entry.program) m_GraphsReplaced = true;
				entry.program = std::move(program);
				++m_GraphGeneration;
			}
			if (!caster) m_GraphProblems.erase(key.graph);
			if (graph) RecordCompileResult(file, variant, true, {});
			return;
		}
		m_Stats.compilationFailures++;
		if (!graph) return;                                       // (nobody has it any more)
		std::vector<GraphProblem> problems = GraphCompileProblems(job->message);
		std::string text;
		for (const GraphProblem& problem : problems)
		{
			const GraphNode* node = problem.node ? graph->Graph().Find(problem.node) : nullptr;
			text += (text.empty() ? "" : "\n") + (node ? "the node '" + node->Label() + "': " : std::string()) + problem.text;
		}
		m_GraphProblems[key.graph] = std::move(problems);
		RecordCompileResult(file, variant, false, text);
	}

	void ShaderCache::UpdateGraphs()
	{
		std::lock_guard<std::mutex> lock(m_CacheMutex);
		if (m_GraphJobs > 0)
			for (auto& [key, entry] : m_Graphs)
				if (entry.job && entry.job->done) { --m_GraphJobs; FinishGraphJob(key, entry); }
		if (m_CurrentFrame % 240 != 0) return;
		// graphs that nothing has any more
		for (auto it = m_Graphs.begin(); it != m_Graphs.end(); )
		{
			if (!it->second.graph.expired() || it->second.job) { ++it; continue; }
			m_GraphProblems.erase(it->first.graph);
			m_GraphsReplaced = true;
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
