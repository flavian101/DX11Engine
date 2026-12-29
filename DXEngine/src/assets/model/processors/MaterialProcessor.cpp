#include "dxpch.h"
#include "core/Log.h"
#include "MaterialProcessor.h"
#include "assets/model/TextureSearch.h"
#include "resources/material/Material.h"
#include "TextureLoader.h"
#include "RHI/GraphicsDevice.h"
#include "renderer/Renderer.h"
#include "MaterialMapPlan.h"
#include "assets/model/GltfNotes.h"
#include <assimp/GltfMaterial.h>      // AI_MATKEY_GLTF_ALPHAMODE
#include <algorithm>
#include <filesystem>
#include <map>

namespace DXEngine
{
	MaterialProcessor::MaterialProcessor(std::shared_ptr<TextureLoader> textureLoader)
		: m_TextureLoader(textureLoader), m_MaterialsProcessed(0)
	{
		if (!m_TextureLoader)
		{
			m_TextureLoader = std::make_shared<TextureLoader>(Renderer::PrimaryDevice());
		}
	}

	std::shared_ptr<Material> MaterialProcessor::ProcessMaterial(
		const aiMaterial* aiMaterial,
		const std::string& directory,
		const ModelLoadOptions& options,
		std::vector<std::string>* warnings,
		const GltfMaterialNotes* notes)
	{
		if (!aiMaterial)
		{
			Log::Warning("Import", "MaterialProcessor: Null aiMaterial");
			return nullptr;
		}

		// Get Material name
		aiString materialName;
		aiMaterial->Get(AI_MATKEY_NAME, materialName);
		std::string name = materialName.C_Str();
		if (name.empty())
			name = "Material_" + std::to_string(m_MaterialsProcessed);

		const ShadingModel model = DetermineShadingModel(aiMaterial);
		auto material = std::make_shared<Material>(name, model);

		const FileFactors fileFactors = LoadBasicProperties(material, aiMaterial);

		if (options.loadTextures)
		{
			LoadAllTextures(material, aiMaterial, directory, options, fileFactors, warnings);
		}
		material->SetRenderState(DetermineRenderState(aiMaterial, *material, options.loadTextures));      // (its pictures say what its alpha is)

		// Configure Material based on loaded textures
		ConfigureMaterialFromTextures(material);
		LoadLayers(*material, aiMaterial, directory, options, notes, warnings);
		m_MaterialsProcessed++;

#ifdef DX_DEBUG
		Log::Trace("Import", "MaterialProcessor: Processed material '" + name +
			"' (Model: " + ShadingModels::Name(model) + ")");
#endif

		return material;
	}

	ShadingModel MaterialProcessor::DetermineShadingModel(const aiMaterial* material) const
	{
		if (!material)
		{
			Log::Warning("Import", "MaterialProcessor: aiMaterial is null");
			return ShadingModel::Unlit;
		}

		// A material the artist marked "no shading" stays unlit.
		int assimpShading = 0;
		if (material->Get(AI_MATKEY_SHADING_MODEL, assimpShading) == AI_SUCCESS && assimpShading == aiShadingMode_NoShading)
			return ShadingModel::Unlit;

		// Everything else is Lit. The old importer also produced "PBR" (when the model had metalness / roughness textures:
		// the same shader), "Emissive" (when the emissive colour was bright: a flat glow that ignored every light) and
		// "Transparent" (opacity < 1: that is a render STATE, see DetermineRenderState). The Lit model reads the emissive
		// colour and map itself, so a glowing part of a model is lit AND glowing.
		return ShadingModel::Lit;
	}

	RenderState MaterialProcessor::DetermineRenderState(const aiMaterial* material, const Material& made, bool withTextures) const
	{
		if (!material) return RenderState{};

		float opacity = 1.0f;
		if (material->Get(AI_MATKEY_OPACITY, opacity) != AI_SUCCESS) opacity = 1.0f;

		// glTF says how its alpha is meant (OPAQUE / MASK / BLEND); no other format does, and then the string stays empty.
		std::string alphaMode;
		aiString mode;
		if (material->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS) alphaMode = mode.C_Str();

		int twoSided = 0;
		if (material->Get(AI_MATKEY_TWOSIDED, twoSided) != AI_SUCCESS) twoSided = 0;

		// the decision itself is a pure function (MaterialMapPlan.h), tested without assimp
		RHI::TextureAlpha picture = RHI::TextureAlpha::Unknown;
		if (withTextures && !made.GetTexture(TextureSlot::Opacity))
		{
			aiString file;
			if (const auto colour = made.GetTexture(TextureSlot::Diffuse)) picture = colour->GetAlpha();
			else if (material->GetTexture(aiTextureType_BASE_COLOR, 0, &file) != AI_SUCCESS && material->GetTexture(aiTextureType_DIFFUSE, 0, &file) != AI_SUCCESS)
				picture = RHI::TextureAlpha::Opaque;                    // it has none (one that is only missing says nothing)
		}
		return ImportedRenderState(alphaMode, opacity, twoSided != 0, picture);
	}

	MaterialProcessor::FileFactors MaterialProcessor::LoadBasicProperties(std::shared_ptr<Material> mat, const aiMaterial* aiMat)
	{
		// Load color properties
		aiColor3D diffuse(1.0f, 1.0f, 1.0f);
		aiColor3D specular(1.0f, 1.0f, 1.0f);
		aiColor3D emissive(0.0f, 0.0f, 0.0f);

		aiMat->Get(AI_MATKEY_COLOR_DIFFUSE, diffuse);
		aiMat->Get(AI_MATKEY_COLOR_SPECULAR, specular);
		aiMat->Get(AI_MATKEY_COLOR_EMISSIVE, emissive);

		// Load scalar properties
		float opacity = 1.0f;
		float shininess = 32.0f;
		float metallic = 0.0f;
		float roughness = 0.5f;

		aiMat->Get(AI_MATKEY_OPACITY, opacity);
		const bool hasShininess = aiMat->Get(AI_MATKEY_SHININESS, shininess) == AI_SUCCESS;
		FileFactors fileFactors;
		fileFactors.metallic  = aiMat->Get(AI_MATKEY_METALLIC_FACTOR, metallic) == AI_SUCCESS;
		fileFactors.roughness = aiMat->Get(AI_MATKEY_ROUGHNESS_FACTOR, roughness) == AI_SUCCESS;

		// Neither roughness nor metallic (OBJ, Collada, 3DS): the sharpness of its highlight says how rough it is. 0 is what they write when nobody
		// set one, and says nothing.
		if (!fileFactors.roughness && hasShininess && shininess > 0.0f) roughness = RoughnessFromShininess(shininess);

		// Written the other way (specular / glossiness)? assimp then reports metallic and roughness all the same: what a file that says nothing
		// means by it, solid metal.
		float glossiness = 0.0f, specularLevel = 1.0f;
		if (aiMat->Get(AI_MATKEY_GLOSSINESS_FACTOR, glossiness) == AI_SUCCESS)
		{
			const float mirrored[3] = { specular.r, specular.g, specular.b };
			const MetalRough m = FromSpecularGlossiness(mirrored, glossiness, aiMat->GetTextureCount(aiTextureType_SPECULAR) > 0);
			metallic = m.metallic; roughness = m.roughness; specularLevel = m.specularLevel;
			if (metallic > 0.0f) diffuse = specular;                      // a metal's colour is what it mirrors
		}

		// Set material properties
		// The opacity goes into `alpha` ONLY. It used to go into the diffuse colour's alpha as well, and the shaders multiplied
		// both: a 50% transparent model came out 25% opaque.
		mat->SetDiffuseColor({ diffuse.r, diffuse.g, diffuse.b, 1.0f });
		mat->SetSpecularColor({ specular.r, specular.g, specular.b, 1.0f });
		mat->SetEmissiveColor({ emissive.r, emissive.g, emissive.b, 1.0f });
		mat->SetShininess(std::clamp(shininess, 1.0f, 128.0f));
		mat->SetAlpha(opacity);
		mat->SetMetallic(metallic);
		mat->SetRoughness(roughness);
		// an imported emissive colour is what the artist authored (glTF: strength 1 unless an extension says more); the
		// engine's default of 3 is for materials made in the editor
		float strength = 1.0f;
		if (aiMat->Get(AI_MATKEY_EMISSIVE_INTENSITY, strength) != AI_SUCCESS || !(strength > 0.0f)) strength = 1.0f;
		mat->SetEmissiveIntensity(strength);
		mat->SetSpecularLevel(specularLevel);
		return fileFactors;
	}

	namespace
	{
		struct KindToAssimp { SourceMap kind; aiTextureType type; };
		const KindToAssimp kKinds[] = {
			{ SourceMap::BaseColor, aiTextureType_BASE_COLOR },        { SourceMap::Diffuse, aiTextureType_DIFFUSE },
			{ SourceMap::Normals, aiTextureType_NORMALS },             { SourceMap::NormalCamera, aiTextureType_NORMAL_CAMERA },
			{ SourceMap::Height, aiTextureType_HEIGHT },               { SourceMap::Specular, aiTextureType_SPECULAR },
			{ SourceMap::Shininess, aiTextureType_SHININESS },         { SourceMap::Emissive, aiTextureType_EMISSIVE },
			{ SourceMap::EmissionColor, aiTextureType_EMISSION_COLOR }, { SourceMap::Metalness, aiTextureType_METALNESS },
			{ SourceMap::DiffuseRoughness, aiTextureType_DIFFUSE_ROUGHNESS }, { SourceMap::AmbientOcclusion, aiTextureType_AMBIENT_OCCLUSION },
			{ SourceMap::Lightmap, aiTextureType_LIGHTMAP },           { SourceMap::Ambient, aiTextureType_AMBIENT },
			{ SourceMap::Opacity, aiTextureType_OPACITY },
		};

		aiTextureType AssimpTypeOf(SourceMap kind)
		{
			for (const KindToAssimp& k : kKinds) if (k.kind == kind) return k.type;
			return aiTextureType_UNKNOWN;
		}
	}

	void MaterialProcessor::LoadAllTextures(
		std::shared_ptr<Material> mat,
		const aiMaterial* aiMat,
		const std::string& directory,
		const ModelLoadOptions& options,
		const FileFactors& fileFactors,
		std::vector<std::string>* warnings)
	{
		auto warn = [&](const std::string& text) { if (warnings) warnings->push_back(mat->GetName() + ": " + text); };

		// 1) every texture file the material names, by kind
		std::map<SourceMap, std::string> files;
		for (const KindToAssimp& k : kKinds)
		{
			const std::string file = GetTextureFilename(aiMat, k.type, directory);
			if (!file.empty()) files[k.kind] = file;
		}

		// Many exporters (OBJ "bump") put a NORMAL map in the HEIGHT slot; the file name tells them apart.
		if (auto height = files.find(SourceMap::Height); height != files.end() && !m_TextureLoader->IsHeightMap(height->second))
		{
			if (files.find(SourceMap::Normals) == files.end() && files.find(SourceMap::NormalCamera) == files.end())
				files[SourceMap::Normals] = height->second;                  // it is the normal map
			else
				warn("'" + height->second + "' looks like a normal map but the material has one already: not used");
			files.erase(SourceMap::Height);
		}

		// 2) the decision (pure, tested): which file feeds which slot, in which channel
		aiString alphaMode;                                                       // (only glTF has one: DetermineRenderState)
		const bool isGltf = aiMat->Get(AI_MATKEY_GLTF_ALPHAMODE, alphaMode) == AI_SUCCESS;
		const MapPlan plan = PlanMaps(files, fileFactors.metallic, fileFactors.roughness, isGltf);
		for (const std::string& w : plan.warnings) warn(w);

		// 3) load them
		for (const MapAssignment& map : plan.maps)
		{
			if (!LoadTextureFile(*mat, map.file, directory, AssimpTypeOf(map.source), map.slot))
			{
				warn("the " + std::string(MaterialSlots::Info(map.slot).name) + " texture '" + map.file + "' could not be loaded");
				if (warnings) m_Missing.push_back({ map.file, TextureSearch::Resolve(map.file, directory) });      // (not in the dry run)
				continue;
			}
			mat->SetDataChannel(map.slot, map.channel);                       // (ignored for slots that have no channel)
		}

		mat->SetNormalFlipY(plan.normalMapIsDirectX && mat->GetTexture(TextureSlot::Normal));
		if (plan.packing && mat->GetTexture(TextureSlot::Specular)) mat->SetPackedChannels(plan.packing->occlusion, plan.packing->roughness, plan.packing->metallic);
		mat->SetSmoothness(TextureSlot::Specular, plan.packing && plan.packing->smoothness && mat->GetTexture(TextureSlot::Specular));
		mat->SetSmoothness(TextureSlot::Roughness, plan.smoothness && mat->GetTexture(TextureSlot::Roughness));

		// 4) a map multiplies its factor: do not let the engine's default silence it
		if (plan.metallicFactorToOne  && mat->GetTexture(TextureSlot::Metallic))  mat->SetMetallic(1.0f);
		if (plan.roughnessFactorToOne && mat->GetTexture(TextureSlot::Roughness)) mat->SetRoughness(1.0f);
		if (mat->GetTexture(TextureSlot::Emissive) && mat->GetProperties().emissiveColor.x + mat->GetProperties().emissiveColor.y + mat->GetProperties().emissiveColor.z <= 0.0f)
			mat->SetEmissiveColor({ 1.0f, 1.0f, 1.0f, 1.0f });                // an emissive map on a black emissive colour would show nothing
	}

	void MaterialProcessor::LoadLayers(Material& mat, const aiMaterial* aiMat, const std::string& directory, const ModelLoadOptions& options, const GltfMaterialNotes* notes, std::vector<std::string>* warnings)
	{
		const MaterialProperties& p = mat.GetProperties();
		aiString mode;
		if (aiMat->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS)         // glTF: other formats use the same keys for other things
		{
			float factor = 1.0f, ior = 1.5f, ignored = 0.0f;
			if (aiMat->Get(AI_MATKEY_GLOSSINESS_FACTOR, ignored) != AI_SUCCESS)
			{
				aiMat->Get(AI_MATKEY_SPECULAR_FACTOR, factor);
				aiMat->Get(AI_MATKEY_REFRACTI, ior);
				if (notes && notes->noReflection) factor = 0.0f;
				mat.SetSpecularLevel(SpecularLevelOf(ior, factor));
			}

			float coat = 0.0f, coatRoughness = 0.0f;                            // (glTF's own default: a mirror)
			aiMat->Get(AI_MATKEY_CLEARCOAT_FACTOR, coat);
			aiMat->Get(AI_MATKEY_CLEARCOAT_ROUGHNESS_FACTOR, coatRoughness);
			if (coat > 0.0f) mat.SetClearCoat(coat, coatRoughness);

			float transmission = 0.0f, thickness = 0.0f, distance = 0.0f;
			aiColor3D absorbs(1.0f, 1.0f, 1.0f);
			aiMat->Get(AI_MATKEY_TRANSMISSION_FACTOR, transmission);
			aiMat->Get(AI_MATKEY_VOLUME_THICKNESS_FACTOR, thickness);
			aiMat->Get(AI_MATKEY_VOLUME_ATTENUATION_DISTANCE, distance);
			aiMat->Get(AI_MATKEY_VOLUME_ATTENUATION_COLOR, absorbs);
			const float colour[3] = { absorbs.r, absorbs.g, absorbs.b };
			const Glass glass = ImportedGlass(transmission, thickness, distance, colour);
			if (glass.transmission > 0.0f && mat.GetShadingModel() == ShadingModel::Lit)
			{
				mat.SetTransmission(glass.transmission);
				mat.SetRefraction(ior >= 1.0f ? ior : 1.5f, glass.thickness);
				mat.SetAbsorption(glass.absorbDistance, { glass.absorbColor[0], glass.absorbColor[1], glass.absorbColor[2] });
				const std::string file = options.loadTextures ? GetTextureFilename(aiMat, aiTextureType_TRANSMISSION, directory) : std::string();
				if (!file.empty() && !LoadTextureFile(mat, file, directory, aiTextureType_TRANSMISSION, TextureSlot::Transmission) && warnings)
				{
					warnings->push_back(mat.GetName() + ": the Transmission texture '" + file + "' could not be loaded");
					m_Missing.push_back({ file, TextureSearch::Resolve(file, directory) });
				}
			}

			float strength = 1.0f;
			if (mat.GetTexture(TextureSlot::AmbientOcclusion) && aiMat->Get(AI_MATKEY_GLTF_TEXTURE_STRENGTH(aiTextureType_LIGHTMAP, 0), strength) == AI_SUCCESS)
				mat.SetOcculsionStrength(strength);
			if (mat.GetTexture(TextureSlot::Normal) && aiMat->Get(AI_MATKEY_GLTF_TEXTURE_SCALE(aiTextureType_NORMALS, 0), strength) == AI_SUCCESS)
				mat.SetNormalScale(strength);
			if (notes && (options.makeLeftHanded || options.flipUVs))                                        // (the file's own way up: its numbers fit)
			{
				mat.SetTextureScale({ notes->tile[0], notes->tile[1] });
				mat.SetTextureOffset({ notes->offset[0], notes->offset[1] });
			}
			if (notes && notes->fps > 0.0f) mat.SetFlipbook(notes->columns, notes->rows, notes->frames, notes->fps);
		}

		const RenderState& state = mat.GetRenderState();
		const bool cutout = state.alphaTest, twoSided = state.cull == RHI::CullMode::None;
		const bool roughnessMap = mat.GetTexture(TextureSlot::Roughness) || mat.GetTexture(TextureSlot::Specular);
		mat.SetRoughness(ImportedRoughness(p.roughness, roughnessMap, cutout));
		mat.SetLightThrough(ImportedLightThrough(cutout, twoSided, p.metallic), { 1.0f, 1.0f, 1.0f });
		if (notes && notes->lightThrough > 0.0f) mat.SetLightThrough(notes->lightThrough, { notes->throughColor[0], notes->throughColor[1], notes->throughColor[2] });
		if (notes && warnings)
			for (const std::string& left : notes->left) warnings->push_back(mat.GetName() + ": " + left);
		if (warnings && cutout && p.metallic >= 0.5f && !mat.GetTexture(TextureSlot::Metallic) && !mat.GetTexture(TextureSlot::Specular))
			warnings->push_back(mat.GetName() + ": cut-out, and the file says it is metal. If these are leaves, set Metallic to 0: they are dark otherwise");
	}

	bool MaterialProcessor::LoadTextureFile(
		Material& mat,
		const std::string& relativePath,
		const std::string& directory,
		aiTextureType type,
		TextureSlot slot)
	{
		if (relativePath.empty())
			return false;

		const std::string fullPath = ResolveTexturePath(relativePath, directory);
		if (fullPath.empty())
			return false;

		// colours are read as sRGB, data as linear: the slot table says which (MaterialSlots.cpp)
		auto texture = m_TextureLoader->LoadTexture(fullPath, type, MaterialSlots::Info(slot).colorSpace);
		if (!texture || !texture->IsValid())
			return false;

		mat.SetTexture(slot, texture);
		return true;
	}

	void MaterialProcessor::ConfigureMaterialFromTextures(std::shared_ptr<Material> mat)
	{
		// (A material's shading model is fixed at construction: nothing here, and no setter, changes it.)

		// Parallax mapping: the shader switch (ENABLE_PARALLAX_MAPPING) follows from the height map being bound; only the
		// strength is configured here.
		if (mat->GetTexture(TextureSlot::Height)) {
			mat->SetHeightScale(0.05f);
		}

		// Configure detail textures (the "details" shader switch itself is kept in sync by SetTexture)
		if (mat->GetTexture(TextureSlot::DetailDiffuse) || mat->GetTexture(TextureSlot::DetailNormal)) {
			mat->SetDetailTextureScale({ 8.0f, 8.0f });
		}
	}

	std::string MaterialProcessor::GetTextureFilename(
		const aiMaterial* material,
		aiTextureType type,
		const std::string& directory)
	{
		if (material->GetTextureCount(type) > 0) {
			aiString path;
			if (material->GetTexture(type, 0, &path) == AI_SUCCESS) {
				std::string texturePath = std::string(path.C_Str());

				// Handle embedded textures (start with '*')
				if (!texturePath.empty() && texturePath[0] == '*')
					return texturePath;

				return TextureSearch::Plain(texturePath);
			}
		}
		return "";
	}

	std::string MaterialProcessor::ResolveTexturePath(
		const std::string& texturePath,
		const std::string& modelDirectory)
	{
		// the one rule, shared with File > Build Game (which copies what this will look for)
		const std::string found = TextureSearch::Resolve(texturePath, modelDirectory);
		if (found.empty())
			Log::Warning("Import", "MaterialProcessor: could not find the texture '" + texturePath + "'");
		return found;
	}
}