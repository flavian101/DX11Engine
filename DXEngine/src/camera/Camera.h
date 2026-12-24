#pragma once
#include <DirectXMath.h>

namespace DXEngine
{
	// ==================================================================
	// Camera: a VIEW and nothing else, the way the renderer of an AAA engine sees one (Unreal's FMinimalViewInfo, Unity's Camera
	// without its components): where the eye is, how it is turned, and a lens (perspective or orthographic). What moves it is someone
	// else's business: the editor's EditorCamera (fly, orbit, pan, frame), the game's FlyCameraController, a scene camera through
	// SceneCamera::Apply. The matrices are kept current on every change, so a const camera always answers right.
	//
	//   rotation  (pitch, yaw, roll) in radians; at (0, 0, 0) the camera looks down -Z with +Y up. Positive pitch looks up, positive
	//             yaw turns to the right (as seen on screen).
	// ==================================================================
	class Camera
	{
	public:
		Camera();

		// fov: vertical, radians. aspect: width / height.
		void SetProjectionParams(float fov, float aspect, float nearPlane, float farPlane);
		void SetAspectRatio(float aspect);

		// Orthographic: no perspective, 'height' world units from the bottom of the picture to the top (the width follows the aspect).
		void SetOrthographic(bool orthographic, float height = 10.0f);
		bool  IsOrthographic() const { return m_Orthographic; }
		float GetOrthographicHeight() const { return m_OrthoHeight; }

		void SetPosition(const DirectX::XMFLOAT3& position) { m_Position = position; UpdateViewMatrix(); }
		void SetRotation(const DirectX::XMFLOAT3& rotation) { m_Rotation = rotation; UpdateViewMatrix(); }
		// Say so when the camera did not move to where it is now but was put there (another camera's view, a teleport). What a renderer carries
		// over from picture to picture then starts over: the temporal anti-aliasing, the eye that is used to the light. Far jumps it notices
		// by itself (Temporal::IsCut).
		void     Cut() { ++m_Cuts; }
		uint32_t GetCuts() const { return m_Cuts; }
		DirectX::XMFLOAT3 GetPositionFloat3() const { return m_Position; }
		DirectX::XMFLOAT3 GetRotationFloat3() const { return m_Rotation; }
		DirectX::XMVECTOR GetPositionVector() const noexcept { return DirectX::XMLoadFloat3(&m_Position); }

		const DirectX::XMFLOAT4X4& GetViewMatrix4X4() const { return m_ViewMatrix; }
		const DirectX::XMFLOAT4X4& GetProjection4X4() const { return m_ProjectionMatrix; }
		DirectX::XMMATRIX GetViewMatrix() const noexcept { return DirectX::XMLoadFloat4x4(&m_ViewMatrix); }
		DirectX::XMMATRIX GetProjectionMatrix() const noexcept { return DirectX::XMLoadFloat4x4(&m_ProjectionMatrix); }

		// The way it looks, and the picture's right and up, in world space (unit length).
		DirectX::XMFLOAT3 GetForwardVector() const;
		DirectX::XMFLOAT3 GetScreenRight() const;
		DirectX::XMFLOAT3 GetUpVector() const;
		// The camera's own +X turned with it. NOTE: with the -Z forward this is the picture's LEFT; GetScreenRight is the right.
		DirectX::XMFLOAT3 GetRightVector() const;

		float GetFieldOfView() const { return m_FieldOfView; }     // vertical, radians
		float GetAspectRatio() const { return m_AspectRatio; }
		float GetNearPlane() const { return m_NearPlane; }
		float GetFarPlane() const { return m_FarPlane; }

	private:
		void UpdateViewMatrix();
		void UpdateProjectionMatrix();
		DirectX::XMFLOAT3 Rotate(float x, float y, float z) const;

		DirectX::XMFLOAT3 m_Position{ -10.0f, 8.0f, 0.0f };
		DirectX::XMFLOAT3 m_Rotation{ 0.0f, 0.0f, 0.0f };
		DirectX::XMFLOAT4X4 m_ViewMatrix;
		DirectX::XMFLOAT4X4 m_ProjectionMatrix;

		float m_FieldOfView = DirectX::XM_PIDIV4;
		float m_AspectRatio = 16.0f / 9.0f;
		float m_NearPlane = 0.5f;
		float m_FarPlane = 1000.0f;
		bool  m_Orthographic = false;
		float m_OrthoHeight = 10.0f;
		uint32_t m_Cuts = 0;
	};
}
