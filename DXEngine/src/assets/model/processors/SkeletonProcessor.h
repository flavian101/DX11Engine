#pragma once
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>
#include <assimp/scene.h>
#include <DirectXMath.h>

namespace DXEngine
{
	class Skeleton;
	class SkeletonProcessor
	{
	public:
		SkeletonProcessor() = default;

		// One skeleton for the whole model: the bones of 'mesh' (the one with the most) first, then what only other meshes hang on, then
		// the joints between them.
		std::shared_ptr<Skeleton> ProcessSkeleton(const aiScene* scene, const aiMesh* mesh);

		// Nodes that are no bone themselves but carry bones, and stand or move so that it matters
		static std::vector<std::string> JointsBetween(const aiScene* scene, const std::unordered_map<std::string, int>& bones);

		void ProcessNodeHierarchy(
			const aiNode* node,
			const aiScene* scene,
			std::shared_ptr<Skeleton> skeleton,
			int parentIndex,
			std::unordered_map<std::string, int>& boneMapping
		);

		bool ValidateSkeleton(std::shared_ptr<Skeleton> skeleton) const;
		bool ValidateBoneHierarchy(std::shared_ptr<Skeleton> skeleton, int boneIndex, std::vector<bool>& visited)const;
		DirectX::XMFLOAT4X4 ConvertMatrix(const aiMatrix4x4& matrix);

		size_t GetBonesProcessed() const { return m_BonesProcessed; }
		void ResetStats() { m_BonesProcessed = 0; }

	private:
		size_t m_BonesProcessed = 0;
	};
}
