#include "dxpch.h"
#include "core/Log.h"
#include "MeshProcessor.h"
#include "resources/mesh/TangentMath.h"
#include "scene/animation/AnimationController.h"
#include <assimp/GltfMaterial.h>
#include <cmath>

namespace DXEngine
{
	namespace
	{
		bool IsGltf(const aiMaterial* material)
		{
			aiString mode;                                      // (only glTF has one)
			return material && material->Get(AI_MATKEY_GLTF_ALPHAMODE, mode) == AI_SUCCESS;
		}

		// Colours of three numbers have no alpha, which means 1; assimp leaves it at 0, and what is blended would be gone. A mesh that means to be
		// invisible all over is nobody's.
		bool HasAlpha(const aiMesh* mesh)
		{
			for (unsigned int i = 0; i < mesh->mNumVertices; ++i)
				if (mesh->mColors[0][i].a > 0.0f) return true;
			return false;
		}

		// See VertexColorUse. White ones change nothing: they would only make the vertices larger.
		bool WantsColors(const aiMesh* mesh, const aiMaterial* material, VertexColorUse use)
		{
			if (use == VertexColorUse::Off || !mesh->HasVertexColors(0)) return false;
			const bool gltf = IsGltf(material);
			if (use == VertexColorUse::Auto && !gltf && material &&
				(material->GetTextureCount(aiTextureType_DIFFUSE) > 0 || material->GetTextureCount(aiTextureType_BASE_COLOR) > 0)) return false;
			const bool alpha = gltf && HasAlpha(mesh);
			for (unsigned int i = 0; i < mesh->mNumVertices; ++i)
			{
				const aiColor4D& c = mesh->mColors[0][i];
				if (c.r < 0.999f || c.g < 0.999f || c.b < 0.999f || (alpha && c.a < 0.999f)) return true;
			}
			return false;
		}

		float ToLinear(float v) { return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f); }
	}

	std::shared_ptr<MeshResource> MeshProcessor::ProcessMesh(
		const aiMesh* aiMesh,
		const aiScene* scene,
		std::shared_ptr<Skeleton> skeleton,
		const ModelLoadOptions& options)
	{
		if (!aiMesh || !scene)
		{
			Log::Warning("Import", "MeshProcessor: Invalid aiMesh or scene");
			return nullptr;
		}

		// FIX: Determine if THIS mesh needs skinning
		bool meshNeedsSkinning = aiMesh->HasBones() && skeleton;

		const aiMaterial* material = aiMesh->mMaterialIndex < scene->mNumMaterials ? scene->mMaterials[aiMesh->mMaterialIndex] : nullptr;
		const bool colors = WantsColors(aiMesh, material, options.vertexColors);

		// Create vertex layout based on mesh properties
		VertexLayout layout = CreateVertexLayout(aiMesh, meshNeedsSkinning, colors, options);

		// Create and setup vertex data
		auto vertexData = std::make_unique<VertexData>(layout);
		vertexData->Resize(aiMesh->mNumVertices);

		// FIX: Only initialize bone data if THIS mesh has bones
		if (meshNeedsSkinning)
		{
			InitializeBoneData(vertexData.get(), aiMesh->mNumVertices);
			// Process bone weights before vertex attributes
			ProcessBoneWeights(aiMesh, vertexData.get(), skeleton);
		}

		// Process vertex attributes (positions, normals, etc)
		ProcessVertexData(aiMesh, vertexData.get(), skeleton);
		if (colors)
		{
			// glTF's are linear and may be see-through; the others are written as one sees them, and their alpha is seldom meant
			const bool gltf = IsGltf(material), alpha = gltf && HasAlpha(aiMesh);
			for (unsigned int i = 0; i < aiMesh->mNumVertices; ++i)
			{
				const aiColor4D& c = aiMesh->mColors[0][i];
				const DirectX::XMFLOAT4 color = gltf ? DirectX::XMFLOAT4(c.r, c.g, c.b, alpha ? c.a : 1.0f) : DirectX::XMFLOAT4(ToLinear(c.r), ToLinear(c.g), ToLinear(c.b), 1.0f);
				vertexData->SetAttribute(i, RHI::VertexAttributeType::Color0, color);
			}
		}

		// Create index data
		auto indexData = std::make_unique<IndexData>(
			aiMesh->mNumVertices > 65535 ? IndexType::UInt32 : IndexType::UInt16);

		ProcessIndexData(aiMesh, indexData.get());

		// Create mesh resource
		std::string meshName = aiMesh->mName.C_Str();
		if (meshName.empty())
			meshName = "ProcessedMesh_" + std::to_string(m_MeshesProcessed);

		auto meshResource = std::make_unique<MeshResource>(meshName);
		meshResource->SetVertexData(std::move(vertexData));
		meshResource->SetIndexData(std::move(indexData));
		meshResource->SetTopology(RHI::PrimitiveTopology::TriangleList);

		// Generate missing data if requested
		if (options.generateNormals && !aiMesh->HasNormals()) {
			meshResource->GenerateNormals();
		}

		if (options.generateTangents && !aiMesh->HasTangentsAndBitangents()) {
			meshResource->GenerateTangents();
		}

		// Generate bounds
		meshResource->GenerateBounds();

		m_MeshesProcessed++;

#ifdef DX_DEBUG
		Log::Trace("Import", "MeshProcessor: Processed mesh '" + meshName +
			"' - Skinned: " + (meshNeedsSkinning ? "Yes" : "No"));
#endif

		return meshResource;
	}

	void MeshProcessor::ProcessVertexData(
		const aiMesh* aiMesh,
		VertexData* vertexData,
		std::shared_ptr<Skeleton> skeleton)
	{
		for (unsigned int i = 0; i < aiMesh->mNumVertices; i++) {
			// Position
			if (aiMesh->HasPositions()) {
				DirectX::XMFLOAT3 pos(
					aiMesh->mVertices[i].x,
					aiMesh->mVertices[i].y,
					aiMesh->mVertices[i].z);
				vertexData->SetAttribute(i, RHI::VertexAttributeType::Position, pos);
			}

			// Normal
			if (aiMesh->HasNormals()) {
				DirectX::XMFLOAT3 normal(
					aiMesh->mNormals[i].x,
					aiMesh->mNormals[i].y,
					aiMesh->mNormals[i].z);
				vertexData->SetAttribute(i, RHI::VertexAttributeType::Normal, normal);
			}

			// Texture coordinates
			if (aiMesh->HasTextureCoords(0)) {
				DirectX::XMFLOAT2 uv(
					aiMesh->mTextureCoords[0][i].x,
					aiMesh->mTextureCoords[0][i].y);
				vertexData->SetAttribute(i, RHI::VertexAttributeType::TexCoord0, uv);
			}

			// Tangents
			if (aiMesh->HasTangentsAndBitangents()) {
				// The 4th component is the handedness: B = cross(N, T) * w must be assimp's bitangent. (It used to be a
				// constant 1, which lit a normal map upside down on every mirrored UV island.)
				const DirectX::XMFLOAT3 t3(aiMesh->mTangents[i].x, aiMesh->mTangents[i].y, aiMesh->mTangents[i].z);
				float handedness = 1.0f;
				if (aiMesh->HasNormals())
				{
					const DirectX::XMFLOAT3 n3(aiMesh->mNormals[i].x, aiMesh->mNormals[i].y, aiMesh->mNormals[i].z);
					const DirectX::XMFLOAT3 b3(aiMesh->mBitangents[i].x, aiMesh->mBitangents[i].y, aiMesh->mBitangents[i].z);
					handedness = TangentMath::Handedness(n3, t3, b3);
				}
				DirectX::XMFLOAT4 tangent(t3.x, t3.y, t3.z, handedness);
				vertexData->SetAttribute(i, RHI::VertexAttributeType::Tangent, tangent);
			}

			// Additional UV sets
			for (unsigned int uvSet = 1; uvSet < aiMesh->GetNumUVChannels() && uvSet < 4; uvSet++) {
				if (aiMesh->HasTextureCoords(uvSet)) {
					DirectX::XMFLOAT2 uv(
						aiMesh->mTextureCoords[uvSet][i].x,
						aiMesh->mTextureCoords[uvSet][i].y);

					RHI::VertexAttributeType uvType = static_cast<RHI::VertexAttributeType>(
						static_cast<int>(RHI::VertexAttributeType::TexCoord0) + uvSet);

					vertexData->SetAttribute(i, uvType, uv);
				}
			}
		}
	}

	void MeshProcessor::ProcessBoneWeights(
		const aiMesh* aiMesh,
		VertexData* vertexData,
		std::shared_ptr<Skeleton> skeleton)
	{
		if (!aiMesh->HasBones() || !skeleton)
		{
			Log::Warning("Import", "MeshProcessor: Invalid aiMesh or skeleton for bone weights");
			return;
		}

		// Temporary storage for bone influences per vertex
		struct VertexBoneData {
			std::vector<std::pair<int, float>> influences; // bone index and weight
		};
		std::vector<VertexBoneData> vertexBoneData(aiMesh->mNumVertices);

		// Collect all bone influences
		for (unsigned int boneIndex = 0; boneIndex < aiMesh->mNumBones; boneIndex++)
		{
			const aiBone* bone = aiMesh->mBones[boneIndex];
			std::string boneName = bone->mName.C_Str();

			int skeletonBoneIndex = skeleton->GetBoneIndex(boneName);
			if (skeletonBoneIndex < 0) {
				Log::Warning("Import", "MeshProcessor: Bone not found in skeleton: " +
					boneName);
				continue;
			}

			for (unsigned int weightIndex = 0; weightIndex < bone->mNumWeights; weightIndex++) {
				const aiVertexWeight& weight = bone->mWeights[weightIndex];
				unsigned int vertexId = weight.mVertexId;
				float weightValue = weight.mWeight;

				if (vertexId < aiMesh->mNumVertices && weightValue > 0.0001f) {
					vertexBoneData[vertexId].influences.push_back(
						{ skeletonBoneIndex, weightValue });
				}
			}
		}

		// Assign top 4 influences to each vertex
		int verticesWithoutWeights = 0;
		for (unsigned int i = 0; i < aiMesh->mNumVertices; i++)
		{
			auto& influences = vertexBoneData[i].influences;

			if (influences.empty()) {
				verticesWithoutWeights++;
				continue;
			}

			// Sort by weight (descending)
			std::sort(influences.begin(), influences.end(),
				[](const auto& a, const auto& b) { return a.second > b.second; });

			// Take top 4 and normalize
			DirectX::XMINT4 indices(0, 0, 0, 0);
			DirectX::XMFLOAT4 weights(0.0f, 0.0f, 0.0f, 0.0f);

			float totalWeight = 0.0f;
			size_t count = std::min(influences.size(), size_t(4));

			for (size_t j = 0; j < count; j++) {
				reinterpret_cast<int*>(&indices)[j] = influences[j].first;
				reinterpret_cast<float*>(&weights)[j] = influences[j].second;
				totalWeight += influences[j].second;
			}

			// Normalize weights
			if (totalWeight > 0.0f) {
				weights.x /= totalWeight;
				weights.y /= totalWeight;
				weights.z /= totalWeight;
				weights.w /= totalWeight;
			}

			vertexData->SetAttribute(i, RHI::VertexAttributeType::BlendIndices, indices);
			vertexData->SetAttribute(i, RHI::VertexAttributeType::BlendWeights, weights);
		}

		if (verticesWithoutWeights > 0) {
			Log::Warning("Import", "MeshProcessor: Warning - " +
				std::to_string(verticesWithoutWeights) +
				" vertices have no bone weights");
		}
	}

	void MeshProcessor::InitializeBoneData(VertexData* vertexData, size_t vertexCount)
	{
		// Initialize all vertices with zero bone data
		DirectX::XMFLOAT4 zeroWeights(0.0f, 0.0f, 0.0f, 0.0f);
		DirectX::XMINT4 zeroIndices(0, 0, 0, 0);

		for (size_t i = 0; i < vertexCount; i++) {
			vertexData->SetAttribute(i, RHI::VertexAttributeType::BlendWeights, zeroWeights);
			vertexData->SetAttribute(i, RHI::VertexAttributeType::BlendIndices, zeroIndices);
		}
	}

	void MeshProcessor::ProcessIndexData(const aiMesh* aiMesh, IndexData* indexData)
	{
		for (unsigned int i = 0; i < aiMesh->mNumFaces; i++) {
			const aiFace& face = aiMesh->mFaces[i];

			// Only process triangles
			if (face.mNumIndices == 3) {
				indexData->AddTriangle(
					face.mIndices[0],
					face.mIndices[1],
					face.mIndices[2]);
			}
		}
	}

	VertexLayout MeshProcessor::CreateVertexLayout(
		const aiMesh* aiMesh,
		bool needsSkinning,
		bool colors,
		const ModelLoadOptions& options) const
	{
		VertexLayout layout;

		// Position is always required
		layout.Position();

		// Normals
		if (aiMesh->HasNormals() || options.generateNormals) {
			layout.Normal();
		}

		// Texture coordinates
		if (aiMesh->HasTextureCoords(0)) {
			layout.TexCoord(0);
		}

		// Tangents
		if (aiMesh->HasTangentsAndBitangents() || options.generateTangents) {
			layout.Tangent();
		}

		// Additional UV sets
		for (unsigned int i = 1; i < aiMesh->GetNumUVChannels() && i < 4; i++) {
			layout.TexCoord(i);
		}

		if (colors) {
			layout.Color(0);
		}

		// Only add skinning data if THIS mesh actually needs it
		if (needsSkinning) {
			layout.BlendData();
#ifdef DX_DEBUG
			Log::Trace("Import", "MeshProcessor: Adding blend data to vertex layout");
#endif
		}

		layout.Finalize();
		return layout;
	}
}