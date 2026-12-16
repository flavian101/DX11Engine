#pragma once
// ============================================================================
// EditorCamera: how the editor's view moves, the way Unreal's and Unity's scene views do. It owns a Camera (a plain view) and the
// navigation state around it: the pivot it orbits, the fly speed, the orthographic axis views, the glide of F.
//
//   right button + W A S D, Q E   fly (Shift: 3x); the wheel while flying changes the speed       Fly / Look
//   Alt + left drag               orbit the pivot                                                    Orbit
//   middle drag                   pan: the picture follows the mouse                                 Pan
//   Alt + right drag              dolly toward the pivot                                             Dolly
//   wheel                         zoom toward the point under the cursor                             ZoomToward
//   F                             glide to frame the selection                                       Frame (+ Update)
//   view axis / numpad            top, front, side views (orthographic); 5 toggles orthographic      SetView / SetOrthographic
//
// Pure: it is told the mouse movement in pixels and the keys held, and knows nothing of ImGui or windows (ViewportPanel and the
// Editor feed it). So every move is testable.
// ============================================================================
#include <DirectXMath.h>
#include <cstdint>
#include <memory>

namespace DXEngine
{
    class Camera;

    class EditorCamera
    {
    public:
        enum class View : uint8_t { Perspective, Top, Bottom, Front, Back, Right, Left };

        EditorCamera();

        const std::shared_ptr<Camera>& GetCamera() const { return m_Camera; }

        // where it is and how it is turned (pitch, yaw, roll as Camera); setting either stops a glide
        void SetPose(const DirectX::XMFLOAT3& position, const DirectX::XMFLOAT3& rotation);
        DirectX::XMFLOAT3 GetPosition() const;
        DirectX::XMFLOAT3 GetRotation() const;

        float GetMoveSpeed() const { return m_MoveSpeed; }               // metres per second
        void  SetMoveSpeed(float speed);
        float lookSensitivity = 0.0025f;                                  // radians per pixel
        float fastMultiplier = 3.0f;                                      // Shift while flying

        // ---- the moves --------------------------------------------------------------------------------------------------------
        void Look(float dx, float dy);                                    // turn in place (fly's mouse); pixels, right / down positive
        struct FlyKeys { float forward = 0, right = 0, up = 0; bool fast = false; };   // each -1 .. 1
        void Fly(const FlyKeys& keys, float dt);
        void Orbit(float dx, float dy);                                   // around the pivot; pixels
        void Pan(float dx, float dy, float viewportHeight);               // the point under the mouse stays under it
        void Dolly(float pixels);                                         // toward the pivot (positive) / away
        void ZoomToward(const DirectX::XMFLOAT3& point, float wheel);     // wheel notches; positive = closer

        // The pivot Orbit turns around and Dolly approaches. Moving the camera with Fly / Pan carries it along.
        void SetPivot(const DirectX::XMFLOAT3& pivot);
        DirectX::XMFLOAT3 GetPivot() const { return m_Pivot; }
        float DistanceToPivot() const;

        // Frames a sphere: keeps the way it looks and backs off until it fits (never past 45 % of the far plane: then it looks down
        // on it). glideSeconds 0 = at once; else Update moves it there, easing out.
        void Frame(const DirectX::XMFLOAT3& center, float radius, float glideSeconds = 0.25f);
        void Update(float dt);                                            // the glide
        bool IsGliding() const { return m_GlideTime < m_GlideDuration; }

        // ---- views ------------------------------------------------------------------------------------------------------------
        // An axis view: looks along the axis at the pivot, orthographic, framing what the perspective view framed there.
        // Perspective: back to perspective, as it looked. Turning the view (Look, Orbit) leaves an axis view for perspective, as Unity does.
        void SetView(View view);
        View GetView() const { return m_View; }
        void SetOrthographic(bool orthographic);
        bool IsOrthographic() const;

    private:
        void Apply();                                                     // the state -> the camera
        void Pull();                                                      // the camera, moved by someone else -> the state
        void StopGlide() { m_GlideTime = m_GlideDuration = 0.0f; }
        void LeaveAxisView();

        std::shared_ptr<Camera> m_Camera;
        DirectX::XMFLOAT3 m_Position{ 0.0f, 5.0f, 10.0f };
        float m_Pitch = 0.0f, m_Yaw = 0.0f;
        DirectX::XMFLOAT3 m_Pivot{ 0.0f, 0.0f, 0.0f };
        float m_MoveSpeed = 8.0f;
        View  m_View = View::Perspective;

        // the glide (F)
        DirectX::XMFLOAT3 m_GlideFrom{}, m_GlideTo{};
        float m_GlideFromPitch = 0, m_GlideToPitch = 0;
        float m_GlideFromOrtho = 0, m_GlideToOrtho = 0;
        float m_GlideTime = 0.0f, m_GlideDuration = 0.0f;
    };
}
