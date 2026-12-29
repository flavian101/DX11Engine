#pragma once
#include "MaterialTypes.h"
#include "MaterialProperties.h"
#include <map>
#include <string>
#include <memory>
#include "RHI/GraphicsDevice.h"

namespace DXEngine {

	class ShaderProgram;
	class MaterialGraphAsset;

	class Material
	{
	public:
		Material(const std::string& name = "DefaultMaterial", ShadingModel model = ShadingModel::Lit);
		~Material();

		// WHAT the pixels compute. Only SetShadingModel changes it: no other setter does behind your back (Material used to turn itself from
		// Lit into PBR when you set a metallic or roughness value). Sky, Terrain and Water read the values in their own way: change
		// between the others only (MaterialSetup::UseShading).
		ShadingModel GetShadingModel() const { return m_Model; }
		void SetShadingModel(ShadingModel model) { m_Model = model; }

		const std::string& GetName()const { return m_Name; }
		void SetName(const std::string& name) { m_Name = name; }
		
		//Material Properties
		MaterialProperties& GetProperties() { return m_Properties; }
		const MaterialProperties& GetProperties() const { return m_Properties; }

		//setTextures
		void SetTexture(TextureSlot slot, std::shared_ptr <RHI::ITexture> texture);
		std::shared_ptr<RHI::ITexture> GetTexture(TextureSlot slot) const;
		const std::vector<std::shared_ptr<RHI::ITexture>>& GetTextures() const { return m_Textures; }   // index == TextureSlot == register

		// Bit i set = a texture is bound in slot i. DERIVED from the textures themselves (SetTexture is its only writer), so
		// it cannot disagree with them. The shader variant is chosen from this (see MaterialSlots.h).
		uint64_t GetTextureMask() const { return m_TextureMask; }

		// ========== Constant Buffer ==========
		RHI::IBuffer* GetConstantBuffer() { return m_ConstantBuffer.get(); }
		void UpdateConstantBuffer(RHI::IGraphicsDevice* device);

		// ========== Render State: HOW it is drawn (independent of the shading model) ==========
		RenderState&       GetRenderState()       { return m_State; }
		const RenderState& GetRenderState() const { return m_State; }
		void SetRenderState(const RenderState& state) { m_State = state; }

		// The state it is drawn with now: the one above, but for a surface that is fading (RenderState::fades).
		RenderState GetDrawnState() const;
		// Fading: 'fades', and an alpha below 1. Only that alpha counts: its pictures' and its colour's meant nothing while it was solid.
		bool IsFading() const;
		// ... and there is nothing left of it: it need not be drawn.
		bool IsGone() const { return m_Properties.alpha <= 0.0f && IsFading(); }
		// A solid thing that fades is see-through, but not into itself: its depth is drawn first, so that only what is nearest of it is seen
		// (ForwardPass). Not one with holes: which of its pixels are there only its picture knows.
		bool FadesInOnePiece() const
		{
			return m_State.blend == RHI::BlendMode::Opaque && !m_State.alphaTest && IsFading() && HidesWhatIsBehind(m_State);
		}

		// Derived from the state, never stored: the draw-order bucket and "is this surface alpha blended".
		RenderQueue GetRenderQueue() const
		{
			return m_State.queue == RenderQueue::Auto && (IsGlass() || IsFading()) ? RenderQueue::Transparent : ResolveRenderQueue(m_State);
		}
		bool        IsBlended() const      { return DXEngine::IsBlended(m_State) || IsFading(); }

		// Glass: a Lit surface light goes through (SetTransmission). It is no matter of blending: the picture behind it is read, bent and
		// coloured by the shader, and what comes out replaces the pixel, with its depth (ForwardPass, ResourceCache::GetPipeline).
		// Metal lets nothing through: solid metal is not glass, whatever the number says (a map can still say where it is metal).
		bool IsGlass() const
		{
			return m_Model == ShadingModel::Lit && m_Properties.transmission > 0.0f
				&& (m_Properties.metallic < 1.0f || GetTexture(TextureSlot::Metallic) || GetTexture(TextureSlot::Specular));
		}
		// ... and water does the same.
		bool ReadsWhatIsBehind() const { return IsGlass() || m_Model == ShadingModel::Water; }
		// Solid things do. Blended ones and glass do not, but for glass a picture says is partly solid. One that fades does until half of it is gone.
		bool CastsShadow() const
		{
			if (m_State.blend == RHI::BlendMode::Opaque && IsFading()) return m_Properties.alpha >= 0.5f;
			return GetRenderQueue() == RenderQueue::Opaque
				|| (IsGlass() && ResolveRenderQueue(m_State) == RenderQueue::Opaque && GetTexture(TextureSlot::Transmission) != nullptr);
		}

		// Can pixels of this blended surface be solid (alpha at least kSolidAlpha)? Then they are drawn first, like a cut-out: they hide what
		// is behind them, in whatever order the surfaces come, and only the soft rest is laid over the picture afterwards (ForwardPass).
		// Blending alone writes no depth and is sorted by whole objects, so of leaves in one mesh the ones at the back showed through the
		// ones in front. False for what is see-through everywhere (glass), and where the material chose about its depth itself.
		bool        HasSolidPart() const;

		// Single-field shortcuts (the state is the source of truth)
		void SetBlendMode(RHI::BlendMode mode) { m_State.blend = mode; }
		RHI::BlendMode GetBlendMode() const { return m_State.blend; }
		void SetCullMode(RHI::CullMode mode) { m_State.cull = mode; }
		RHI::CullMode GetCullMode() const { return m_State.cull; }
		void SetAlphaTest(bool on) { m_State.alphaTest = on; }     // cut-out: see RenderState::alphaTest
		bool IsAlphaTest() const   { return m_State.alphaTest; }
		void SetDepthTest(RHI::DepthTestMode mode) { m_State.depthTest = mode; }
		RHI::DepthTestMode GetDepthTest() const { return m_State.depthTest; }

		void SetDiffuseColor(const DirectX::XMFLOAT4& color);
		void SetSpecularColor(const DirectX::XMFLOAT4& color);
		void SetEmissiveColor(const DirectX::XMFLOAT4& color);
		void SetShininess(float shininess);
		void SetAlpha(float alpha);
		void SetMetallic(float metallic);
		void SetRoughness(float roughness);
		// Which channel (0 R, 1 G, 2 B, 3 A) of the slot's image carries the data. Only the packable data slots have one:
		// Roughness, Metallic, AmbientOcclusion (any other slot is ignored, and reads as 0). Out of range is clamped.
		void SetDataChannel(TextureSlot slot, int channel);
		int  GetDataChannel(TextureSlot slot) const;

		// The packed data map (TextureSlot::Specular): the channel of each (0 R .. 3 A, PackedLayout::kNone = 4: the image does not have it).
		void SetPackedChannels(int occlusion, int roughness, int metallic);
		// The image of that slot holds smoothness, 1 - roughness: Roughness, or Specular (the packed one). Any other slot is ignored.
		void SetSmoothness(TextureSlot slot, bool smoothness);
		bool IsSmoothness(TextureSlot slot) const;

		// A DirectX-style normal map (green channel pointing DOWN) is flipped to the engine's OpenGL style when it is sampled.
		void SetNormalFlipY(bool flip);
		bool GetNormalFlipY() const { return m_Properties.dataChannels.w > 0.5f; }

		void SetNormalScale(float scale);
		void SetHeightScale(float scale);
		void SetOcculsionStrength(float strength);
		void SetEmissiveIntensity(float intensity);
		// The layers of a lit surface (MaterialProperties): each is kept in its range.
		void SetSpecularLevel(float level);                               // 0..4, 1 = the usual 4 %
		void SetClearCoat(float amount, float roughness);
		void SetLightThrough(float share, const DirectX::XMFLOAT3& tint);
		void SetTransmission(float share);                                // above 0: glass (IsGlass)
		void SetRefraction(float index, float thickness);                 // 1..3; the mesh's own units, 0 = a thin pane
		void SetAbsorption(float distance, const DirectX::XMFLOAT3& color);   // metres, 0 = none
		// Terrain shading model: metres of ground per repeat of texture layers 0..3 (a) and 4..7 (b). Each is kept at 0.1 m or more (a texture
		// can not repeat infinitely often) and finite.
		void SetTerrainTiling(const DirectX::XMFLOAT4& a, const DirectX::XMFLOAT4& b);
		// The flat colour (linear, 0..1) a terrain layer shows while it has no colour texture. A layer past the last is ignored.
		void SetTerrainColor(uint32_t layer, const DirectX::XMFLOAT3& color);
		// Terrain shading model: a layer's roughness (0..1; its roughness map, if any, is multiplied by it). A layer past the last is ignored.
		void SetTerrainRoughness(uint32_t layer, float roughness);
		// Terrain shading model: MaterialProperties::terrainLayers (height blending, the image masks, the slice count). TerrainLayerArrays::Bind.
		void SetTerrainLayers(const DirectX::XMFLOAT4& info);
		void SetTextureScale(const DirectX::XMFLOAT2& scale);
		void SetTextureOffset(const DirectX::XMFLOAT2& offset);
		// Its pictures are a sheet of frames that play (MaterialProperties::flipbook). 0 frames a second: they are not.
		void SetFlipbook(int columns, int rows, int frames, float framesPerSecond);

		float GetMetallic() const { return m_Properties.metallic; }
		float GetRoughness() const { return m_Properties.roughness; }
		float GetNormalScale() const { return m_Properties.normalScale; }
		float GetHeightScale() const { return m_Properties.heightScale; }

		// Texture configuration
		void SetDetailTextureScale(const DirectX::XMFLOAT2& scale);
		void SetDetailTextureOffset(const DirectX::XMFLOAT2& offset);

		// ========== Override: a material that belongs to ONE object and is based on a shared one ==========
		// A model's materials are shared by every object made from that model (assets are shared and immutable), so editing one
		// in place changes them all, and a scene file can only say "the model's material" for it. An OVERRIDE is the answer: an
		// ordinary Material (own constant buffer, own values) that started as a copy of the shared one and remembers it. The
		// scene file then saves "that model material + what differs" (SceneSerializer), so an edit survives a reload and
		// whatever was not edited keeps following the model.
		// Create one with MaterialFactory::CreateOverride. A material that is no override has no parent.
		//
		// A material FILE (MaterialLibrary) is shared in the same way, and may be changed: its overrides then follow in what they did not
		// change themselves (Follow).
		const std::shared_ptr<Material>& GetParent() const { return m_Parent; }
		bool IsOverride() const { return m_Parent != nullptr; }

		// ========== What should be here and is not ==========
		// The file a slot should show and that could not be loaded. The slot shows something else meanwhile (nothing, or the overridden
		// material's texture), and saving writes this name: a file that was moved is not forgotten. SetTexture ends it.
		void SetMissingTexture(TextureSlot slot, const std::string& file);
		const std::string& GetMissingTexture(TextureSlot slot) const;                       // "" = none
		const std::map<TextureSlot, std::string>& GetMissingTextures() const { return m_MissingTextures; }

		// ========== The graph: an effect on top of all of the above (resources/material/graph) ==========
		// Many materials can draw with one graph. The values of its named nodes are the graph's, unless a material has its own. Which
		// pictures it reads are ordinary textures of the material (TextureSlot::GraphColor0 ...). Another graph: the own values are gone.
		const std::shared_ptr<const MaterialGraphAsset>& GetGraph() const { return m_Graph; }
		void SetGraph(std::shared_ptr<const MaterialGraphAsset> graph);
		// The one the shaders are made with: null for a shading model that knows no graphs, and while the graph does nothing.
		const MaterialGraphAsset* DrawnGraph() const { return m_Graph ? UsableGraph() : nullptr; }
		const std::map<uint32_t, DirectX::XMFLOAT4>& GetGraphValues() const { return m_GraphValues; }      // its own, by the number of the node
		void SetGraphValue(uint32_t node, const DirectX::XMFLOAT4& value);
		void ResetGraphValue(uint32_t node);                                                // the graph's again
		DirectX::XMFLOAT4 GetGraphValue(uint32_t node) const;                               // its own, or else the graph's
		// The file of the graph it draws with, or should (SetMissingGraph: it could not be read; SetGraph ends that). "" = no graph.
		const std::string& GetGraphFile() const;
		void SetMissingGraph(const std::string& file);
		const std::string& GetMissingGraph() const { return m_MissingGraph; }
		// Do its holes come from the graph? Then what it casts and how it moved need the graph as well.
		bool GraphMakesHoles() const;

		// Not a material of its own: it stands where one belongs whose model could not be loaded. The text is that one's entry in the scene
		// file (SceneJson::MaterialListToJson), which is written again as it was. "" = an ordinary material. 'lacks': the model is there, but
		// has no such material.
		void SetStandsFor(const std::string& entry, bool lacks = false) { m_StandsFor = entry; m_ModelLacksIt = lacks; }
		bool ModelLacksIt() const { return m_ModelLacksIt; }
		const std::string& GetStandsFor() const { return m_StandsFor; }

		// Takes over name, values, textures and render state of 'source'. NOT its shading model (it chooses the shader), its identity or
		// its parent. The constant buffer is refreshed at the next draw.
		void CopyValuesFrom(const Material& source);
		// The same with the shading model.
		void TakeOver(const Material& source) { CopyValuesFrom(source); m_Model = source.m_Model; }
		// ... and with what it is based on (a file that was read again: it may be based on something else now).
		void Become(const Material& source) { TakeOver(source); m_Parent = source.m_Parent; }
		// What this one is based on was 'before' and is 'now': each value, texture and state that is still the one it had becomes the new one.
		// (How an image is read, its channel and whether it is smoothness, belongs to the image: it stays with one of its own, and comes with one that follows.)
		void Follow(const Material& before, const Material& now);

		// The file of the project this material is ("assets/materials/brass.dxmat", MaterialLibrary); "" = it is no file's.
		const std::string& GetFile() const { return m_File; }
		void SetFile(const std::string& file) { m_File = file; }

	private:
		std::string m_Name;
		ShadingModel m_Model;
		MaterialProperties m_Properties;
		std::vector<std::shared_ptr<RHI::ITexture>> m_Textures;
		std::shared_ptr<RHI::IBuffer> m_ConstantBuffer;

		uint64_t m_TextureMask = 0;      // derived from m_Textures, see GetTextureMask()
		bool m_Dirty = true;

		RenderState m_State;             // see RenderState: the pipeline, the draw order and the shadow pass all read this

		std::shared_ptr<Material> m_Parent;   // the shared material this one overrides (null = not an override), see GetParent()
		std::map<TextureSlot, std::string> m_MissingTextures;
		const MaterialGraphAsset* UsableGraph() const;
		std::shared_ptr<const MaterialGraphAsset> m_Graph;
		std::map<uint32_t, DirectX::XMFLOAT4> m_GraphValues;
		std::string m_MissingGraph;
		uint32_t m_GraphVersion = 0;          // of the graph whose values the constant buffer has
		size_t   m_BufferSize = 0;            // (it only grows: the shader made before a node went still reads that far)
		std::string m_StandsFor;
		std::string m_File;
		bool m_ModelLacksIt = false;
		friend class MaterialFactory;
	};


	class MaterialFactory
	{
	public:
		static std::shared_ptr<Material> CreateUnlitMaterial(const std::string& name = "Unlit");
		static std::shared_ptr<Material> CreateLitMaterial(const std::string& name = "Lit");
		// PBR is the Lit shading model: this is CreateLitMaterial with metallic / roughness set (kept for existing callers).
		static std::shared_ptr<Material> CreatePBRMaterial(const std::string& name = "PBR");
		static std::shared_ptr<Material> CreateEmissiveMaterial(const std::string& name = "Emissive");
		static std::shared_ptr<Material> CreateSkyboxMaterial(const std::string& name = "Skybox");
		// Ground made of texture layers (the Terrain shading model): rough, not metallic, no layer textures bound yet (each layer shows its default
		// colour, see TerrainLayers.h).
		static std::shared_ptr<Material> CreateTerrainMaterial(const std::string& name = "Terrain");
		// Water (the Water shading model): blended, seen from both sides, clear in the shallows and dark blue-green where deep.
		static std::shared_ptr<Material> CreateWaterMaterial(const std::string& name = "Water");
		// Falling water (Waterfall.ps.hlsl): its diffuse colour is white water, its specular colour clear water
		static std::shared_ptr<Material> CreateWaterfallMaterial(const std::string& name = "Waterfall");
		// Transparent = the Lit shading model + a blended RenderState (there is no separate "transparent" shader).
		static std::shared_ptr<Material> CreateTransparentMaterial(const std::string& name = "Transparent");
		// Clear, smooth glass that bends what is behind it (thickness 0.5: a thing of about a metre, filled).
		static std::shared_ptr<Material> CreateGlassMaterial(const std::string& name = "Glass");
		static std::shared_ptr<Material> CreateCutoutMaterial(const std::string& name = "Cutout");      // Lit + RenderState::Cutout (leaves, grass, fences)

		// An override of 'source' (see Material::GetParent): a new material with the same shading model, values, textures and render
		// state. Overriding an override gives a COPY of it that has the same parent, which is what duplicating an object needs (a material
		// file's material is a parent itself, also when it is based on a model's). Null in, null out.
		static std::shared_ptr<Material> CreateOverride(const std::shared_ptr<Material>& source);


		// Create material from config
	};

}