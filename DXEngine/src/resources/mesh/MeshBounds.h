#pragma once
#include <DirectXMath.h>
#include <cfloat>

namespace DXEngine
{
	// The box and the ball around something, in its own space. A new box is empty: Expand makes it larger.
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
}
