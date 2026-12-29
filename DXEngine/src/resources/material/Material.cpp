#include "dxpch.h"
#include "core/Log.h"
#include "Material.h"
#include "MaterialFields.h"
#include "graph/MaterialGraphAsset.h"
#include "graph/MaterialGraphNodes.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace DXEngine {

	Material::Material(const std::string& name, ShadingModel model)
		: m_Name(name)
		, m_Model(model)
		, m_Textures(kTextureSlotCount, nullptr)
	{}

	Material::~Material()
	{}

	void Material::CopyValuesFrom(const Material& source)
	{
		if (&source == this) return;
		m_Name       = source.m_Name;
		m_Properties = source.m_Properties;
		m_Textures   = source.m_Textures;
		m_TextureMask = source.m_TextureMask;
		m_MissingTextures = source.m_MissingTextures;
		m_Graph      = source.m_Graph;
		m_GraphValues = source.m_GraphValues;
		m_MissingGraph = source.m_MissingGraph;
		m_State      = source.m_State;
		m_Dirty      = true;            // our own constant buffer has not seen these values
	}

	void Material::Follow(const Material& before, const Material& now)
	{
		const auto own = [&](TextureSlot slot) { return GetTexture(slot) != before.GetTexture(slot) || GetMissingTexture(slot) != before.GetMissingTexture(slot); };
		const auto part = [&](TextureSlot slot, const auto& mine, const auto& was, const auto& is)
		{
			if (own(slot)) return mine;
			const bool another = now.GetTexture(slot) != before.GetTexture(slot) || now.GetMissingTexture(slot) != before.GetMissingTexture(slot);
			return another || mine == was ? is : mine;
		};
		const DirectX::XMFLOAT4 c = m_Properties.dataChannels, &cWas = before.m_Properties.dataChannels, &cIs = now.m_Properties.dataChannels;
		const DirectX::XMFLOAT4 p = m_Properties.packedChannels, &pWas = before.m_Properties.packedChannels, &pIs = now.m_Properties.packedChannels;
		m_Properties.dataChannels = { part(TextureSlot::Roughness, c.x, cWas.x, cIs.x), part(TextureSlot::Metallic, c.y, cWas.y, cIs.y),
		                              part(TextureSlot::AmbientOcclusion, c.z, cWas.z, cIs.z), part(TextureSlot::Normal, c.w, cWas.w, cIs.w) };
		const bool smooth[] = { IsSmoothness(TextureSlot::Roughness), IsSmoothness(TextureSlot::Specular) };
		m_Properties.packedChannels = { part(TextureSlot::Specular, p.x, pWas.x, pIs.x), part(TextureSlot::Specular, p.y, pWas.y, pIs.y), part(TextureSlot::Specular, p.z, pWas.z, pIs.z), 0.0f };
		SetSmoothness(TextureSlot::Roughness, part(TextureSlot::Roughness, smooth[0], before.IsSmoothness(TextureSlot::Roughness), now.IsSmoothness(TextureSlot::Roughness)));
		SetSmoothness(TextureSlot::Specular, part(TextureSlot::Specular, smooth[1], before.IsSmoothness(TextureSlot::Specular), now.IsSmoothness(TextureSlot::Specular)));
		for (const MaterialFieldInfo& field : MaterialFields::All())
		{
			if (field.offset == offsetof(MaterialProperties, dataChannels) || field.offset == offsetof(MaterialProperties, packedChannels)) continue;      // (above)
			if (MaterialFields::Differs(field, m_Properties, before.m_Properties)) continue;
			float values[4] = {};
			MaterialFields::Read(field, now.m_Properties, values);
			MaterialFields::Write(field, m_Properties, values);
		}
		for (size_t i = 0; i < m_Textures.size(); ++i)
		{
			const TextureSlot slot = static_cast<TextureSlot>(i);
			if (m_Textures[i] != before.m_Textures[i] || GetMissingTexture(slot) != before.GetMissingTexture(slot)) continue;
			SetTexture(slot, now.m_Textures[i]);
			SetMissingTexture(slot, now.GetMissingTexture(slot));
		}
		if (GetGraphFile() == before.GetGraphFile() && m_Graph == before.m_Graph)
		{
			const auto own = [](const Material& m, uint32_t node) { const auto it = m.m_GraphValues.find(node); return it == m.m_GraphValues.end() ? nullptr : &it->second; };
			const auto same = [](const DirectX::XMFLOAT4* a, const DirectX::XMFLOAT4* b) { return a && b ? std::memcmp(a, b, sizeof(*a)) == 0 : a == b; };
			std::map<uint32_t, DirectX::XMFLOAT4> values = now.m_GraphValues;
			const bool another = now.m_Graph != before.m_Graph || now.m_MissingGraph != before.m_MissingGraph;
			const auto keep = [&](uint32_t node)                      // (values of a graph that is not used any more mean nothing)
			{
				if (another || same(own(*this, node), own(before, node))) return;
				if (const DirectX::XMFLOAT4* mine = own(*this, node)) values[node] = *mine; else values.erase(node);
			};
			for (const auto& [node, value] : m_GraphValues) keep(node);
			for (const auto& [node, value] : before.m_GraphValues) keep(node);
			m_Graph = now.m_Graph;
			m_MissingGraph = now.m_MissingGraph;
			m_GraphValues = std::move(values);
		}
		if (m_State == before.m_State) m_State = now.m_State;
		if (m_Model == before.m_Model) m_Model = now.m_Model;
		if (m_Name == before.m_Name)   m_Name = now.m_Name;
		m_Dirty = true;
	}

	bool Material::IsFading() const
	{
		if (!m_State.fades || !(m_Properties.alpha < 1.0f) || m_State.queue != RenderQueue::Auto) return false;
		if (m_State.blend != RHI::BlendMode::Opaque && m_State.blend != RHI::BlendMode::Additive) return false;      // (the others go by it anyway)
		if (m_Model != ShadingModel::Lit && m_Model != ShadingModel::Unlit && m_Model != ShadingModel::Emissive) return false;
		if (IsGlass()) return false;                                                      // (the shader mixes it by its alpha already)
		const MaterialGraphAsset* graph = DrawnGraph();
		return !graph || graph->Code().opacityText.empty();                               // (it says itself how solid it is)
	}

	RenderState Material::GetDrawnState() const
	{
		RenderState state = m_State;
		if (!IsFading()) return state;
		if (state.blend == RHI::BlendMode::Additive) state.blend = RHI::BlendMode::AdditiveByAlpha;
		else state.blend = RHI::BlendMode::AlphaBlend;
		state.alphaTest = false;                          // (half gone, a leaf would lose all of its pixels at once: ShaderFeature::FadesCutout)
		return state;
	}

	bool Material::HasSolidPart() const
	{
		if (IsGlass()) return false;                                                      // (it writes its depth anyway)
		if (m_State.blend != RHI::BlendMode::AlphaBlend && m_State.blend != RHI::BlendMode::Premultiplied) return false;
		if (m_State.depthWrite != DepthWriteMode::Auto) return false;
		if (m_State.depthTest != RHI::DepthTestMode::Less && m_State.depthTest != RHI::DepthTestMode::LessEqual) return false;
		if (m_Model != ShadingModel::Lit && m_Model != ShadingModel::Unlit && m_Model != ShadingModel::Emissive) return false;    // the ones with the alpha test
		if (const MaterialGraphAsset* graph = DrawnGraph(); graph && !graph->Code().opacityText.empty()) return true;      // (it says itself how solid it is)
		return m_Properties.diffuseColor.w * m_Properties.alpha >= kSolidAlpha;         // (a picture only makes it less)
	}

	void Material::SetTexture(TextureSlot slot, std::shared_ptr < RHI::ITexture> texture)
	{
		if (!MaterialSlots::IsValid(slot))
		{
			Log::Warning("Material", "Material::SetTexture: invalid texture slot " + std::to_string(static_cast<uint32_t>(slot)) + " ignored");
			return;
		}

		// The mask is a function of the textures: set while a texture is bound, clear when it is removed (setting nullptr
		// must switch the shader feature OFF, or the variant would still sample a texture that is gone). There is no
		// per-slot switch any more: the slot table decides what each bit means.
		m_Textures[static_cast<size_t>(slot)] = texture;
		if (texture) m_TextureMask |= MaterialSlots::MaskBit(slot);
		else         m_TextureMask &= ~MaterialSlots::MaskBit(slot);
		m_MissingTextures.erase(slot);

		m_Dirty = true;
	}

	void Material::SetMissingTexture(TextureSlot slot, const std::string& file)
	{
		if (!MaterialSlots::IsValid(slot)) return;
		if (file.empty()) m_MissingTextures.erase(slot);
		else              m_MissingTextures[slot] = file;
	}

	const std::string& Material::GetMissingTexture(TextureSlot slot) const
	{
		static const std::string none;
		const auto it = m_MissingTextures.find(slot);
		return it == m_MissingTextures.end() ? none : it->second;
	}

	std::shared_ptr<RHI::ITexture> Material::GetTexture(TextureSlot slot) const
	{
		return MaterialSlots::IsValid(slot) ? m_Textures[static_cast<size_t>(slot)] : nullptr;
	}

	void Material::UpdateConstantBuffer(RHI::IGraphicsDevice* device)
	{
		if (!m_Dirty && !(m_Graph && m_GraphVersion != m_Graph->Version())) return;

		// A material with a graph has the numbers of its nodes after its own (graphValues in common.hlsli). Only such a one pays for them.
		static_assert(sizeof(MaterialProperties) % 16 == 0 && sizeof(MaterialProperties) + (MaterialGraph::kMostId + 1) * GraphNode::kValues * 16 <= 65536);
		std::vector<DirectX::XMFLOAT4> all;
		const void* data = &m_Properties;
		size_t size = sizeof(MaterialProperties);
		if (m_Graph)
		{
			constexpr size_t own = sizeof(MaterialProperties) / sizeof(DirectX::XMFLOAT4);
			all.resize(std::max(own + m_Graph->Graph().ValueCount(), m_BufferSize / sizeof(DirectX::XMFLOAT4)));
			std::memcpy(all.data(), &m_Properties, sizeof(MaterialProperties));
			for (const GraphNode& node : m_Graph->Graph().Nodes())
				std::copy(node.values.begin(), node.values.end(), all.begin() + own + MaterialGraph::ValueAt(node.id, 0));
			for (const GraphNode* node : m_Graph->Graph().Parameters())
				if (const auto it = m_GraphValues.find(node->id); it != m_GraphValues.end()) all[own + MaterialGraph::ValueAt(node->id, 0)] = it->second;
			data = all.data();
			size = all.size() * sizeof(DirectX::XMFLOAT4);
		}

		if (!m_ConstantBuffer || size > m_BufferSize)
		{
			// (a graph that is being made gets node after node: some room, not a new buffer for each)
			if (m_Graph) { all.resize(std::min<size_t>(all.size() + 16 * GraphNode::kValues, 4096)); data = all.data(); size = all.size() * sizeof(DirectX::XMFLOAT4); }
			RHI::BufferDesc desc;
			desc.type = RHI::BufferType::Uniform;
			desc.usage = RHI::BufferUsage::Dynamic;
			desc.size = static_cast<uint32_t>(size);
			desc.debugName = "Material_" + m_Name;
			m_ConstantBuffer = device->CreateBuffer(desc);
			m_BufferSize = size;
		}

		if (m_ConstantBuffer)
		{
			m_ConstantBuffer->Update(data, static_cast<uint32_t>(size));
			m_Dirty = false;
			m_GraphVersion = m_Graph ? m_Graph->Version() : 0;
		}
	}

	// ========== the graph ==========
	void Material::SetGraph(std::shared_ptr<const MaterialGraphAsset> graph)
	{
		if (graph != m_Graph) m_GraphValues.clear();
		m_Graph = std::move(graph);
		m_MissingGraph.clear();
		m_Dirty = true;
	}

	const MaterialGraphAsset* Material::UsableGraph() const
	{
		const bool knows = m_Model == ShadingModel::Lit || m_Model == ShadingModel::Unlit || m_Model == ShadingModel::Emissive;      // (EvaluateSurface)
		return knows && !m_Graph->DoesNothing() ? m_Graph.get() : nullptr;
	}

	void Material::SetGraphValue(uint32_t node, const DirectX::XMFLOAT4& value)
	{
		m_GraphValues[node] = value;
		m_Dirty = true;
	}

	void Material::ResetGraphValue(uint32_t node)
	{
		m_GraphValues.erase(node);
		m_Dirty = true;
	}

	DirectX::XMFLOAT4 Material::GetGraphValue(uint32_t node) const
	{
		if (const auto it = m_GraphValues.find(node); it != m_GraphValues.end()) return it->second;
		const GraphNode* found = m_Graph ? m_Graph->Graph().Find(node) : nullptr;
		return found ? found->values[0] : DirectX::XMFLOAT4{};
	}

	const std::string& Material::GetGraphFile() const { return m_Graph ? m_Graph->File() : m_MissingGraph; }

	void Material::SetMissingGraph(const std::string& file)
	{
		m_MissingGraph = file;
		if (!file.empty()) m_Graph.reset();
		m_Dirty = true;
	}

	bool Material::GraphMakesHoles() const
	{
		const MaterialGraphAsset* graph = m_State.alphaTest ? DrawnGraph() : nullptr;
		return graph && !graph->Code().opacityText.empty();
	}

	void Material::SetDiffuseColor(const DirectX::XMFLOAT4& color)
	{
		m_Properties.diffuseColor = color;
		m_Dirty = true;
	}

	void Material::SetSpecularColor(const DirectX::XMFLOAT4& color)
	{
		m_Properties.specularColor = color;
		m_Dirty = true;
	}

	void Material::SetEmissiveColor(const DirectX::XMFLOAT4& color)
	{
		m_Properties.emissiveColor = color;
		m_Dirty = true;
	}

	void Material::SetShininess(float shininess)
	{
		m_Properties.shininess = std::max(1.0f, shininess);
		m_Dirty = true;
	}

	void Material::SetAlpha(float alpha)
	{
		m_Properties.alpha = std::clamp(alpha, 0.0f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetMetallic(float metallic)
	{
		m_Properties.metallic = std::clamp(metallic, 0.0f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetRoughness(float roughness)
	{
		m_Properties.roughness = std::clamp(roughness, 0.04f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetDataChannel(TextureSlot slot, int channel)
	{
		float* target = nullptr;
		switch (slot)
		{
		case TextureSlot::Roughness:        target = &m_Properties.dataChannels.x; break;
		case TextureSlot::Metallic:         target = &m_Properties.dataChannels.y; break;
		case TextureSlot::AmbientOcclusion: target = &m_Properties.dataChannels.z; break;
		default: return;
		}
		*target = static_cast<float>(std::clamp(channel, 0, 3));
		m_Dirty = true;
	}

	int Material::GetDataChannel(TextureSlot slot) const
	{
		switch (slot)
		{
		case TextureSlot::Roughness:        return static_cast<int>(m_Properties.dataChannels.x);
		case TextureSlot::Metallic:         return static_cast<int>(m_Properties.dataChannels.y);
		case TextureSlot::AmbientOcclusion: return static_cast<int>(m_Properties.dataChannels.z);
		default: return 0;
		}
	}

	void Material::SetPackedChannels(int occlusion, int roughness, int metallic)
	{
		const auto channel = [](int c) { return static_cast<float>(std::clamp(c, 0, 4)); };
		m_Properties.packedChannels = { channel(occlusion), channel(roughness), channel(metallic), m_Properties.packedChannels.w };
		m_Dirty = true;
	}

	void Material::SetSmoothness(TextureSlot slot, bool smoothness)
	{
		if (slot != TextureSlot::Roughness && slot != TextureSlot::Specular) return;
		const bool own = slot == TextureSlot::Roughness ? smoothness : IsSmoothness(TextureSlot::Roughness);
		const bool packed = slot == TextureSlot::Specular ? smoothness : IsSmoothness(TextureSlot::Specular);
		m_Properties.packedChannels.w = (own ? 1.0f : 0.0f) + (packed ? 2.0f : 0.0f);
		m_Dirty = true;
	}

	bool Material::IsSmoothness(TextureSlot slot) const
	{
		const float w = m_Properties.packedChannels.w;
		return slot == TextureSlot::Specular ? w > 1.5f : slot == TextureSlot::Roughness && (w > 2.5f || (w > 0.5f && w < 1.5f));
	}

	void Material::SetNormalFlipY(bool flip)
	{
		m_Properties.dataChannels.w = flip ? 1.0f : 0.0f;
		m_Dirty = true;
	}

	void Material::SetNormalScale(float scale)
	{
		m_Properties.normalScale = std::max(0.0f, scale);
		m_Dirty = true;
	}

	void Material::SetHeightScale(float scale)
	{
		m_Properties.heightScale = std::clamp(scale, 0.0f, 0.2f);
		m_Dirty = true;
	}

	void Material::SetOcculsionStrength(float strength)
	{
		m_Properties.occlusionStrength = std::clamp(strength, 0.0f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetEmissiveIntensity(float intensity)
	{
		m_Properties.emissiveIntensity = std::max(0.0f, intensity);
		m_Dirty = true;
	}
	void Material::SetSpecularLevel(float level)
	{
		m_Properties.specularLevel = std::clamp(level, 0.0f, 4.0f);
		m_Dirty = true;
	}

	void Material::SetClearCoat(float amount, float roughness)
	{
		m_Properties.clearCoat = std::clamp(amount, 0.0f, 1.0f);
		m_Properties.clearCoatRoughness = std::clamp(roughness, 0.04f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetLightThrough(float share, const DirectX::XMFLOAT3& tint)
	{
		m_Properties.lightThrough = std::clamp(share, 0.0f, 1.0f);
		m_Properties.throughColor = { std::clamp(tint.x, 0.0f, 1.0f), std::clamp(tint.y, 0.0f, 1.0f), std::clamp(tint.z, 0.0f, 1.0f), 1.0f };
		m_Dirty = true;
	}

	void Material::SetTransmission(float share)
	{
		m_Properties.transmission = std::clamp(share, 0.0f, 1.0f);
		m_Dirty = true;
	}

	void Material::SetRefraction(float index, float thickness)
	{
		m_Properties.refraction = std::clamp(index, 1.0f, 3.0f);
		m_Properties.thickness = std::clamp(thickness, 0.0f, 1.0e4f);
		m_Dirty = true;
	}

	void Material::SetAbsorption(float distance, const DirectX::XMFLOAT3& color)
	{
		m_Properties.absorbDistance = std::clamp(distance, 0.0f, 1.0e6f);
		m_Properties.absorbColor = { std::clamp(color.x, 0.0f, 1.0f), std::clamp(color.y, 0.0f, 1.0f), std::clamp(color.z, 0.0f, 1.0f), 1.0f };
		m_Dirty = true;
	}

	void Material::SetDetailTextureScale(const DirectX::XMFLOAT2& scale)
	{
		m_Properties.detailScale = scale;
		m_Dirty = true;
	}
	void Material::SetDetailTextureOffset(const DirectX::XMFLOAT2& offset)
	{
		m_Properties.detailOffset = offset;
		m_Dirty = true;
	}

	void Material::SetTextureScale(const DirectX::XMFLOAT2& scale)
	{
		m_Properties.textureScale = scale;
		m_Dirty = true;
	}

	void Material::SetTerrainTiling(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b)
	{
		const auto clean = [](float v) { return std::isfinite(v) ? std::clamp(v, 0.1f, 100000.0f) : 4.0f; };
		m_Properties.terrainTileA = { clean(a.x), clean(a.y), clean(a.z), clean(a.w) };
		m_Properties.terrainTileB = { clean(b.x), clean(b.y), clean(b.z), clean(b.w) };
		m_Dirty = true;
	}

	void Material::SetTerrainColor(uint32_t layer, const DirectX::XMFLOAT3& color)
	{
		if (layer >= 8) return;
		const DirectX::XMFLOAT4 usual = DefaultTerrainColor(layer);
		const auto clean = [](float v, float fallback) { return std::isfinite(v) ? std::clamp(v, 0.0f, 1.0f) : fallback; };
		m_Properties.terrainColor[layer] = { clean(color.x, usual.x), clean(color.y, usual.y), clean(color.z, usual.z), m_Properties.terrainColor[layer].w };   // (w: the roughness)
		m_Dirty = true;
	}

	void Material::SetTerrainRoughness(uint32_t layer, float roughness)
	{
		if (layer >= 8) return;
		m_Properties.terrainColor[layer].w = std::isfinite(roughness) ? std::clamp(roughness, 0.0f, 1.0f) : 1.0f;
		m_Dirty = true;
	}

	void Material::SetTerrainLayers(const DirectX::XMFLOAT4& info)
	{
		const float blend = std::isfinite(info.x) ? std::clamp(info.x, 0.0f, 1.0f) : 0.0f;
		m_Properties.terrainLayers = { blend, info.y, info.z, info.w };
		m_Dirty = true;
	}

	void Material::SetTextureOffset(const DirectX::XMFLOAT2& offset)
	{
		m_Properties.textureOffset = offset;
		m_Dirty = true;
	}
	
	void Material::SetFlipbook(int columns, int rows, int frames, float framesPerSecond)
	{
		columns = std::clamp(columns, 1, 256);
		rows = std::clamp(rows, 1, 256);
		const float fps = std::isfinite(framesPerSecond) ? std::clamp(framesPerSecond, 0.0f, 240.0f) : 0.0f;
		m_Properties.flipbook = { static_cast<float>(columns), static_cast<float>(rows), static_cast<float>(std::clamp(frames, 1, columns * rows)), fps };
		m_Dirty = true;
	}

	std::shared_ptr<Material> MaterialFactory::CreateUnlitMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Unlit);
		mat->SetDiffuseColor({ 1.0f, 1.0f, 1.0f, 1.0f });
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateLitMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Lit);
		mat->SetDiffuseColor({ 0.8f, 0.8f, 0.8f, 1.0f });
		mat->SetSpecularColor({ 0.5f, 0.5f, 0.5f, 1.0f });
		mat->SetShininess(32.0f);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreatePBRMaterial(const std::string& name)
	{
		auto mat = CreateLitMaterial(name);     // PBR IS the Lit shading model
		mat->SetMetallic(0.0f);
		mat->SetRoughness(0.5f);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateEmissiveMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Emissive);
		mat->SetEmissiveColor({ 1.0f, 1.0f, 1.0f, 1.0f });
		mat->SetEmissiveIntensity(3.0f);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateWaterMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Water);
		mat->SetDiffuseColor({ 0.012f, 0.070f, 0.095f, 1.0f });     // deep water (linear)
		mat->SetSpecularColor({ 0.09f, 0.28f, 0.24f, 1.0f });       // the shallows
		mat->SetAlpha(0.92f);
		mat->SetRoughness(0.08f);
		mat->SetNormalScale(1.0f);
		mat->SetTextureScale({ 7.0f, 0.6f });                       // metres between crests, speed
		mat->SetDetailTextureScale({ 4.0f, 0.35f });                // metres of water that look deep, foam
		RenderState state = RenderState::Blended();
		state.cull = RHI::CullMode::None;
		mat->SetRenderState(state);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateWaterfallMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Waterfall);
		mat->SetDiffuseColor({ 0.80f, 0.83f, 0.87f, 1.0f });        // white water
		mat->SetSpecularColor({ 0.09f, 0.28f, 0.24f, 1.0f });       // clear, where it bends over the edge
		mat->SetTextureOffset({ 1.0f, 0.0f });                      // how white it is
		RenderState state = RenderState::Blended();
		state.blend = RHI::BlendMode::Premultiplied;
		state.cull = RHI::CullMode::None;
		mat->SetRenderState(state);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateTerrainMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Terrain);
		mat->SetMetallic(0.0f);
		mat->SetRoughness(0.9f);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateSkyboxMaterial(const std::string& name)
	{
		auto mat = std::make_shared<Material>(name, ShadingModel::Sky);
		mat->SetRenderState(RenderState::Sky());
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateTransparentMaterial(const std::string& name)
	{
		auto mat = CreateLitMaterial(name);
		mat->SetDiffuseColor({ 1.0f, 1.0f, 1.0f, 0.5f });
		mat->SetRenderState(RenderState::Blended());
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateGlassMaterial(const std::string& name)
	{
		auto mat = CreateLitMaterial(name);
		mat->SetDiffuseColor({ 1.0f, 1.0f, 1.0f, 1.0f });
		mat->SetRoughness(0.0f);
		mat->SetTransmission(1.0f);
		mat->SetRefraction(1.5f, 0.5f);
		return mat;
	}

	std::shared_ptr<Material> MaterialFactory::CreateCutoutMaterial(const std::string& name)
	{
		auto mat = CreateLitMaterial(name);
		mat->SetRenderState(RenderState::Cutout());
		return mat;
	}


	std::shared_ptr<Material> MaterialFactory::CreateOverride(const std::shared_ptr<Material>& source)
	{
		if (!source) return nullptr;
		auto result = std::make_shared<Material>(source->GetName(), source->GetShadingModel());
		result->CopyValuesFrom(*source);
		result->m_Parent = source->m_Parent && source->m_File.empty() ? source->m_Parent : source;      // (an override of an override has the original as parent)
		return result;
	}
}