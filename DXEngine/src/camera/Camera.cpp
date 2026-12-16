#include "dxpch.h"
#include "camera/Camera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
	using namespace DirectX;

	Camera::Camera()
	{
		UpdateViewMatrix();
		UpdateProjectionMatrix();
	}

	void Camera::SetProjectionParams(float fov, float aspect, float nearPlane, float farPlane)
	{
		m_FieldOfView = fov;
		m_AspectRatio = aspect;
		m_NearPlane = nearPlane;
		m_FarPlane = farPlane;
		UpdateProjectionMatrix();
	}

	void Camera::SetAspectRatio(float aspect)
	{
		if (!(aspect > 0.0f) || !std::isfinite(aspect)) return;      // a minimised window gives 0 / 0
		m_AspectRatio = aspect;
		UpdateProjectionMatrix();
	}

	void Camera::SetOrthographic(bool orthographic, float height)
	{
		m_Orthographic = orthographic;
		if (height > 1e-4f && std::isfinite(height)) m_OrthoHeight = height;
		UpdateProjectionMatrix();
	}

	XMFLOAT3 Camera::Rotate(float x, float y, float z) const
	{
		const XMMATRIX r = XMMatrixRotationRollPitchYaw(m_Rotation.x, m_Rotation.y, m_Rotation.z);
		XMFLOAT3 out;
		XMStoreFloat3(&out, XMVector3TransformNormal(XMVectorSet(x, y, z, 0.0f), r));
		return out;
	}

	XMFLOAT3 Camera::GetForwardVector() const { return Rotate(0.0f, 0.0f, -1.0f); }
	XMFLOAT3 Camera::GetRightVector() const   { return Rotate(1.0f, 0.0f, 0.0f); }
	XMFLOAT3 Camera::GetScreenRight() const   { return Rotate(-1.0f, 0.0f, 0.0f); }
	XMFLOAT3 Camera::GetUpVector() const      { return Rotate(0.0f, 1.0f, 0.0f); }

	void Camera::UpdateViewMatrix()
	{
		const XMFLOAT3 f = GetForwardVector(), u = GetUpVector();
		XMStoreFloat4x4(&m_ViewMatrix, XMMatrixLookToLH(XMLoadFloat3(&m_Position), XMLoadFloat3(&f), XMLoadFloat3(&u)));
	}

	void Camera::UpdateProjectionMatrix()
	{
		const XMMATRIX projection = m_Orthographic
			? XMMatrixOrthographicLH(m_OrthoHeight * m_AspectRatio, m_OrthoHeight, m_NearPlane, m_FarPlane)
			: XMMatrixPerspectiveFovLH(m_FieldOfView, m_AspectRatio, m_NearPlane, m_FarPlane);
		XMStoreFloat4x4(&m_ProjectionMatrix, projection);
	}
}
