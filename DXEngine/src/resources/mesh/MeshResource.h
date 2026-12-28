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
	class MeshBvh;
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

	// A run of the index buffer that one draw reads.
	struct IndexRange
	{
		uint32_t start = 0;
		uint32_t count = 0;
	};

	// One coarser LEVEL OF DETAIL of a mesh: the same vertices, fewer triangles. Its triangles follow the mesh's own in the index buffer, one
	// range per drawn submesh (one for a mesh without submeshes), so a level draws exactly like level 0 with other numbers.
	struct MeshLod
	{
		float error = 0.0f;                   // how far its surface is from the full one, at most, in the mesh's own units
		std::vector<IndexRange> ranges;       // [drawn submesh]
		size_t triangles = 0;
	};

	// How the levels are made (ModelImportSettings gives them per model).
	struct LodSettings
	{
		uint32_t levels = 4;                  // coarser levels made at most (level 0, the mesh itself, is not counted)
		float    reduction = 0.5f;            // each level aims at this share of the triangles of the one before
		size_t   minTriangles = 256;          // a mesh with fewer triangles gets no levels; a level is not made below a quarter of this
		float    normalWeight = 0.5f;         // what a changed normal counts against a moved surface (times the mesh's size): small for something large and rough, whose
		                                      // error would be all normals, and which would then be drawn far finer than can be seen
		float    maxError = 0.1f;             // the surface may move this much at most, relative to the mesh's size
		const std::vector<uint8_t>* keep = nullptr;      // per vertex, 1 = it stays where it is in every level (where another mesh meets it), and no small piece goes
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
		// The same with bounds that are known already (a cooked model): the vertices are not walked.
		void SetVertexData(std::unique_ptr<VertexData> vertexData, const BoundingBox& box, const BoundingSphere& sphere);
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

		// ---- levels of detail (see MeshLod). Level 0 is the mesh itself; GenerateLods appends the coarser ones (meshoptimizer's simplifier:
		// normals respected, the seams between submeshes kept, small separate pieces may go) and returns how many it made: it stops early when a level would hardly be smaller than the one
		// before. Any earlier levels are replaced. New index data drops them (SetIndexData).
		uint32_t GenerateLods(const LodSettings& settings = {});
		void ClearLods();
		// Levels made earlier (a cooked model): the index data set before already holds their triangles after the first 'baseIndexCount'.
		void SetLods(std::vector<MeshLod> lods, size_t baseIndexCount);
		uint32_t GetLodCount() const { return 1 + static_cast<uint32_t>(m_Lods.size()); }
		const std::vector<MeshLod>& GetLods() const { return m_Lods; }
		// The error of a level in the mesh's units (0 for level 0); a level past the last is the last.
		float GetLodError(uint32_t lod) const;
		// What a draw of drawn submesh 'submesh' at level 'lod' reads (a level past the last is the last). The whole buffer for a mesh
		// without submeshes at level 0; {0, 0} for a mesh without indices.
		IndexRange GetIndexRange(size_t submesh, uint32_t lod = 0) const;
		size_t GetLodTriangleCount(uint32_t lod) const;
		// The indices of level 0 (the mesh's own triangles): the levels' triangles follow them in the buffer.
		size_t GetBaseIndexCount() const;

		// The triangles sorted for rays (MeshBvh): built the first time it is asked for, dropped when the vertices, the indices or the
		// submeshes change. Null when the mesh has no positions. Call them on the thread that changes the mesh (the main one).
		// GetBvh builds it now (or waits for the build PrepareBvh started). PrepareBvh never makes the caller wait for a big mesh: it
		// returns the tree when it is there, and otherwise starts building it on a worker (JobSystem) and returns null; a mesh of
		// fewer than kBvhInlineTriangles triangles is built at once, which takes about a millisecond.
		static constexpr size_t kBvhInlineTriangles = 20000;
		std::shared_ptr<const MeshBvh> GetBvh() const;
		std::shared_ptr<const MeshBvh> PrepareBvh() const;
		bool IsBvhBuilding() const;

		// How far one repeat of a texture reaches over drawn submesh 'submesh' (0 texture coordinate to 1), in the mesh's units, where it is
		// stretched the most: from it and the distance follows how finely a texture is seen (TextureStreaming). Looked at in some hundred
		// triangles, the first time it is asked for. 0: no texture coordinates, or all the same. A huge number: it cannot be said.
		float GetRepeatLength(size_t submesh) const;

		// A new number, never used by another mesh, each time the vertices, the indices or the submeshes change: for what is worked out from
		// the triangles (the scatter system's places on a model). 0 = nothing was ever set.
		uint64_t GetDataVersion() const { return m_DataVersion; }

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

		// ONE CHUNK of a terrain as an ordinary mesh (see TerrainChunks; the terrain itself is drawn by the GPU from its height image, and
		// TerrainPatch.vs.hlsl computes every vertex exactly as this does, which is what terrain_gpu_render_tests compares): only the samples of 'chunk', but positions, texture coordinates and normals
		// are those of the WHOLE terrain, so every chunk lives in the terrain's own space (the entity's transform places them all
		// alike) and two neighbours give the very same vertex on their shared border: no crack, no lighting seam, no texture jump.
		// Tangents come from the same slope as the normals instead of from the triangles inside the chunk, because a border vertex
		// would otherwise average only the triangles on its own side and light a normal map differently from its neighbour.
		static std::unique_ptr<MeshResource> CreateTerrainChunk(const std::string& name, const Heightfield& heightfield,
			const TerrainChunk& chunk, float uvRepeat = 1.0f);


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
		std::vector<MeshLod> m_Lods;                  // level 1, 2, ...
		size_t m_BaseIndexCount = 0;                  // with levels: the indices before theirs

		BoundingBox m_BoundingBox;
		BoundingSphere m_BoundingSphere;
		mutable bool m_BoundsDirty = true;

		// The tree, or the build of it under way. A build left behind by a change of the mesh finishes into a slot nobody reads.
		struct BvhSlot;
		mutable std::shared_ptr<BvhSlot> m_Bvh;
		uint64_t m_DataVersion = 0;
		mutable std::vector<float> m_RepeatLengths;    // [drawn submesh] (below 0: not looked at yet)
		void DropBvh();                               // the triangles changed: the tree goes, and the version is a new one

	};



}
