#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "VertexAttribute.h"
#include <DirectXMath.h>
#include <vector>
#include <memory>
#include <string>
#include "IndexData.h"
#include "RHI/GraphicsTypes.h"

namespace DXEngine
{

	class Heightfield;
	struct TerrainChunk;

	struct BoundingBox
	{
		DirectX::XMFLOAT3 min;
		DirectX::XMFLOAT3 max;

		BoundingBox() : min(FLT_MAX, FLT_MAX, FLT_MAX), max(-FLT_MAX, -FLT_MAX, -FLT_MAX) {}
		BoundingBox(const DirectX::XMFLOAT3& minPoint, const DirectX::XMFLOAT3& maxPoint)
			: min(minPoint), max(maxPoint) {
		}

		DirectX::XMFLOAT3 GetCenter() const;
		DirectX::XMFLOAT3 GetExtents() const;
		void GetCorners(DirectX::XMVECTOR corners[8]) const;
		float GetRadius() const;
		void Expand(const DirectX::XMFLOAT3& point);
		void Expand(const BoundingBox& other);
		bool Contains(const DirectX::XMFLOAT3& point) const;
		bool Intersects(const BoundingBox& other) const;
	};


	struct BoundingSphere
	{
		DirectX::XMFLOAT3 center;
		float radius;

		BoundingSphere() : center(0.0f, 0.0f, 0.0f), radius(0.0f) {}
		BoundingSphere(const DirectX::XMFLOAT3& c, float r) : center(c), radius(r) {}

		bool Contains(const DirectX::XMFLOAT3& point) const;
		bool Intersects(const BoundingSphere& other) const;
		bool Intersects(const BoundingBox& box) const;
	};

	struct SubMesh
	{
		std::string name;
		uint32_t indexStart;
		uint32_t indexCount;
		uint32_t vertexStart;    // For when using single vertex buffer
		uint32_t vertexCount;
		uint32_t materialIndex;  // Index into material array
		BoundingBox bounds;

		SubMesh() : indexStart(0), indexCount(0), vertexStart(0), vertexCount(0), materialIndex(0) {}
		SubMesh(const std::string& n, uint32_t idxStart, uint32_t idxCount,
			uint32_t vtxStart = 0, uint32_t vtxCount = 0, uint32_t matIdx = 0)
			: name(n), indexStart(idxStart), indexCount(idxCount)
			, vertexStart(vtxStart), vertexCount(vtxCount), materialIndex(matIdx) {
		}
	};

	class MeshResource
	{
	public:
		MeshResource() = default;
		explicit MeshResource(const std::string& name) : m_Name(name) {}
		virtual ~MeshResource() = default;

		// Basic properties
		const std::string& GetName() const { return m_Name; }
		void SetName(const std::string& name) { m_Name = name; }

		// Vertex data management
		void SetVertexData(std::unique_ptr<VertexData> vertexData);
		const VertexData* GetVertexData() const { return m_VertexData.get(); }
		VertexData* GetVertexData() { return m_VertexData.get(); }

		// Index data management
		void SetIndexData(std::unique_ptr<IndexData> indexData);
		const IndexData* GetIndexData() const { return m_IndexData.get(); }
		IndexData* GetIndexData() { return m_IndexData.get(); }

		// Topology
		void SetTopology(RHI::PrimitiveTopology topology) { m_Topology = topology; }
		RHI::PrimitiveTopology GetTopology() const { return m_Topology; }

		// Submesh management
		void AddSubMesh(const SubMesh& submesh);
		void AddSubMesh(const std::string& name, uint32_t indexStart, uint32_t indexCount,
			uint32_t materialIndex = 0);
		const std::vector<SubMesh>& GetSubMeshes() const { return m_SubMeshes; }
		SubMesh& GetSubMesh(size_t index) { return m_SubMeshes[index]; }
		const SubMesh& GetSubMesh(size_t index) const { return m_SubMeshes[index]; }
		size_t GetSubMeshCount() const { return m_SubMeshes.size(); }

		// Bounding volumes
		const BoundingBox& GetBoundingBox() const { return m_BoundingBox; }
		const BoundingSphere& GetBoundingSphere() const { return m_BoundingSphere; }
		void ComputeBounds();
		void SetBounds(const BoundingBox& box, const BoundingSphere& sphere);

		// Utility methods
		bool IsValid() const;
		bool HasIndices() const { return m_IndexData != nullptr && m_IndexData->GetIndexCount() > 0; }
		bool HasSubmeshes() const { return !m_SubMeshes.empty(); }

		// Mesh generation helpers
		void GenerateNormals();
		void GenerateTangents();
		void GenerateBounds();

		// Import-time optimisation with meshoptimizer: (1) the triangles of every submesh (the whole index buffer when
		// there are none) are reordered for the GPU's vertex cache, submesh ranges stay where they are, so materials and
		// draws are unaffected; (2) the vertices are moved into the order the triangles first use them, and unused
		// vertices are dropped (the submeshes' vertexStart / vertexCount are recomputed). The picture is unchanged.
		// Returns true when index or vertex data changed (so a GPU copy of it is outdated).
		bool OptimizeForRendering();

		// Debug/Statistics
		size_t GetMemoryUsage() const;
		std::string GetDebugInfo() const;

		// Factory methods for common shapes
		static std::unique_ptr<MeshResource> CreateQuad(const std::string& name = "Quad",
			float width = 1.0f, float height = 1.0f);
		static std::unique_ptr<MeshResource> CreateCube(const std::string& name = "Cube",
			float size = 1.0f);
		static std::unique_ptr<MeshResource> CreateSphere(const std::string& name = "Sphere",
			float radius = 1.0f, uint32_t segments = 32);
		static std::unique_ptr<MeshResource> CreateCylinder(const std::string& name = "Cylinder",
			float radius = 1.0f, float height = 2.0f,
			uint32_t segments = 32);
		static std::unique_ptr<MeshResource> CreatePlane(const std::string& name = "Plane",
			float width = 10.0f, float depth = 10.0f,
			uint32_t widthSegments = 10, uint32_t depthSegments = 10);

		// A terrain: one vertex per height sample, normals from the slope, texture coordinates repeated 'uvRepeat' times
		// across the whole terrain (the grass texture tiles instead of stretching over 200 m).
		static std::unique_ptr<MeshResource> CreateTerrain(const std::string& name, const Heightfield& heightfield,
			float uvRepeat = 1.0f);

		// ONE CHUNK of a terrain (see TerrainChunks): only the samples of 'chunk', but positions, texture coordinates and normals
		// are those of the WHOLE terrain, so every chunk lives in the terrain's own space (the entity's transform places them all
		// alike) and two neighbours give the very same vertex on their shared border: no crack, no lighting seam, no texture jump.
		// Tangents come from the same slope as the normals instead of from the triangles inside the chunk, because a border vertex
		// would otherwise average only the triangles on its own side and light a normal map differently from its neighbour.
		static std::unique_ptr<MeshResource> CreateTerrainChunk(const std::string& name, const Heightfield& heightfield,
			const TerrainChunk& chunk, float uvRepeat = 1.0f);

		// The same chunk with the given triangles (samples of the chunk, TerrainChunks::LodTriangles): only the samples they use become
		// vertices, each exactly as in the full mesh.
		static std::unique_ptr<MeshResource> CreateTerrainChunk(const std::string& name, const Heightfield& heightfield,
			const TerrainChunk& chunk, float uvRepeat, const std::vector<uint32_t>& triangles);

	protected:
		virtual void OnBoundsChanged() {}
		virtual void OnDataChanged() {}

	private:
		void InvalidateBounds();

	private:
		std::string m_Name;
		std::unique_ptr<VertexData> m_VertexData;
		std::unique_ptr<IndexData> m_IndexData;
		RHI::PrimitiveTopology m_Topology = RHI::PrimitiveTopology::TriangleList;

		std::vector<SubMesh> m_SubMeshes;

		BoundingBox m_BoundingBox;
		BoundingSphere m_BoundingSphere;
		mutable bool m_BoundsDirty = true;

	};



}
