#pragma once
#include <memory>
#include <assimp/scene.h>
#include <assimp/material.h>
#include "assets/model/ModelLoadOptions.h"
#include "resources/material/MaterialTypes.h"   // TextureSlot (its underlying type must match: no forward declaration)
#include <functional>
#include <utility>
#include <string>
#include <vector>

namespace DXEngine
{ 
	class Material;
	class TextureLoader;

	struct GltfMaterialNotes;

	class MaterialProcessor
	{
	public:
		explicit MaterialProcessor(std::shared_ptr<TextureLoader> textureLoader);      // (never null)

		// 'warnings' (optional) collects what was left out and why: a map that is not used, a file that would not load.
		std::shared_ptr<Material> ProcessMaterial(
			const aiMaterial* aiMaterial,
			const std::string& directory,
			const ModelLoadOptions& options,
			std::vector<std::string>* warnings = nullptr,
			const GltfMaterialNotes* notes = nullptr);              // what the file says that assimp left out (GltfNotes.h)

		// WHAT the pixels compute and HOW the surface is drawn are decided separately (see MaterialTypes.h): an imported
		// material with opacity < 1 is a Lit material with a blended RenderState, not a different kind of material.
		ShadingModel DetermineShadingModel(const aiMaterial* material) const;
		RenderState  DetermineRenderState(const aiMaterial* material, const Material& made, bool withTextures) const;   // 'made': the same material with its textures

		// The texture files that were named but could not be loaded, since the last call: the name in the model and the file it was
		// found as ("" = not found). ModelCache keeps them: when one turns up later, the model is read again.
		struct MissingTexture { std::string name, file; };
		std::vector<MissingTexture> TakeMissing() { return std::exchange(m_Missing, {}); }

		size_t GetMaterialsProcessed() const { return m_MaterialsProcessed; }
		void ResetStats() { m_MaterialsProcessed = 0; }

	private:
		// What the file itself said about the factors (it matters for how a map is combined with them: see MaterialMapPlan.h)
		struct FileFactors { bool metallic = false; bool roughness = false; };

		FileFactors LoadBasicProperties(std::shared_ptr<Material> mat, const aiMaterial* aiMat);

		// Collects the material's texture files, lets MaterialMapPlan decide which feeds which slot and channel, loads them.
		void LoadAllTextures(
			std::shared_ptr<Material>mat,
			const aiMaterial* aiMat, 
			const std::string& directory, 
			const ModelLoadOptions& options,
			const FileFactors& fileFactors,
			std::vector<std::string>* warnings);

		// Loads the texture file (as the model names it) into `slot`. Returns true when it is bound.
		bool LoadTextureFile(Material& mat, const std::string& relativePath,
			const std::string& directory, aiTextureType type, TextureSlot slot);

		void ConfigureMaterialFromTextures(std::shared_ptr<Material> mat);

		// The rest of what the file says about the surface (reflectance, clear coat, strengths, tiling), and what leaves need. Last: it asks
		// how the material is drawn and which maps it got.
		void LoadLayers(Material& mat, const aiMaterial* aiMat, const std::string& directory, const ModelLoadOptions& options, const GltfMaterialNotes* notes, std::vector<std::string>* warnings);

		std::string GetTextureFilename(const aiMaterial* material, aiTextureType type,
			const std::string& directory);

	private:
		std::string ResolveTexturePath(const std::string& texturePath, const std::string& modelDirectory);


	private:
		std::shared_ptr<TextureLoader> m_TextureLoader;
		size_t m_MaterialsProcessed = 0;
		std::vector<MissingTexture> m_Missing;
	};
}
