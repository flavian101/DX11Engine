#include "dxpch.h"
#include "EditorCamera.h"
#include "camera/Camera.h"
#include <algorithm>
#include <cmath>

namespace DXEngine
{
    using namespace DirectX;

    namespace
    {
        constexpr float kPitchLimit = XM_PIDIV2 - 0.01f;      // a free view never looks straight up or down (yaw would be lost)

        XMFLOAT3 Add(const XMFLOAT3& a, const XMFLOAT3& b, float s = 1.0f) { return { a.x + b.x * s, a.y + b.y * s, a.z + b.z * s }; }
        XMFLOAT3 Sub(const XMFLOAT3& a, const XMFLOAT3& b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
        float Dot(const XMFLOAT3& a, const XMFLOAT3& b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
        float Length(const XMFLOAT3& a) { return std::sqrt(Dot(a, a)); }

        // the camera's axes for a pitch and yaw (as Camera: forward -Z at 0, screen right = -X)
        XMFLOAT3 Forward(float pitch, float yaw) { return { -std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch) }; }
        XMFLOAT3 ScreenRight(float yaw) { return { -std::cos(yaw), 0.0f, std::sin(yaw) }; }
        XMFLOAT3 ScreenUp(float pitch, float yaw) { return { std::sin(pitch) * std::sin(yaw), std::cos(pitch), std::sin(pitch) * std::cos(yaw) }; }

        float Lerp(float a, float b, float t) { return a + (b - a) * t; }
    }

    EditorCamera::EditorCamera()
        : m_Camera(std::make_shared<Camera>())
    {
        m_Camera->SetProjectionParams(XM_PI / 3.0f, 16.0f / 9.0f, 0.1f, 1000.0f);   // 60 degrees tall: the scene view of Unity
        m_Pivot = Add(m_Position, Forward(m_Pitch, m_Yaw), 10.0f);
        Apply();
    }

    // Someone moved the Camera itself (Play putting it back, a saved view, a test): adopt that before moving it again, the pivot as
    // far ahead as it was.
    void EditorCamera::Pull()
    {
        const XMFLOAT3 p = m_Camera->GetPositionFloat3(), r = m_Camera->GetRotationFloat3();
        if (p.x == m_Position.x && p.y == m_Position.y && p.z == m_Position.z && r.x == m_Pitch && r.y == m_Yaw) return;
        const float distance = std::clamp(DistanceToPivot(), 0.5f, 100.0f);
        m_Position = p;
        m_Pitch = r.x;
        m_Yaw = r.y;
        m_Pivot = Add(m_Position, Forward(m_Pitch, m_Yaw), distance);
        StopGlide();
    }

    void EditorCamera::Apply()
    {
        m_Camera->SetPosition(m_Position);
        m_Camera->SetRotation({ m_Pitch, m_Yaw, 0.0f });
    }

    void EditorCamera::SetPose(const XMFLOAT3& position, const XMFLOAT3& rotation)
    {
        const float distance = std::clamp(DistanceToPivot(), 1.0f, 100.0f);
        StopGlide();
        m_Position = position;
        m_Pitch = std::clamp(rotation.x, -XM_PIDIV2, XM_PIDIV2);
        m_Yaw = rotation.y;
        m_Pivot = Add(m_Position, Forward(m_Pitch, m_Yaw), distance);
        Apply();
    }

    XMFLOAT3 EditorCamera::GetPosition() const { return m_Camera->GetPositionFloat3(); }
    XMFLOAT3 EditorCamera::GetRotation() const { return m_Camera->GetRotationFloat3(); }

    void EditorCamera::SetMoveSpeed(float speed)
    {
        if (std::isfinite(speed)) m_MoveSpeed = std::clamp(speed, 0.01f, 10000.0f);
    }

    void EditorCamera::SetPivot(const XMFLOAT3& pivot) { Pull(); m_Pivot = pivot; }
    float EditorCamera::DistanceToPivot() const { return Length(Sub(m_Pivot, m_Position)); }

    void EditorCamera::LeaveAxisView()
    {
        if (m_View == View::Perspective) return;
        m_View = View::Perspective;
        SetOrthographic(false);
    }

    // ---- moves ---------------------------------------------------------------------------------------------------------------

    void EditorCamera::Look(float dx, float dy)
    {
        Pull();
        if (dx == 0.0f && dy == 0.0f) return;
        LeaveAxisView();
        StopGlide();
        const float distance = std::max(DistanceToPivot(), 0.5f);
        m_Yaw += dx * lookSensitivity;
        m_Pitch = std::clamp(m_Pitch - dy * lookSensitivity, -kPitchLimit, kPitchLimit);
        m_Pivot = Add(m_Position, Forward(m_Pitch, m_Yaw), distance);    // the pivot stays ahead, as far as it was
        Apply();
    }

    void EditorCamera::Fly(const FlyKeys& keys, float dt)
    {
        Pull();
        XMFLOAT3 direction = Add(XMFLOAT3{ 0.0f, 0.0f, 0.0f }, Forward(m_Pitch, m_Yaw), keys.forward);
        direction = Add(direction, ScreenRight(m_Yaw), keys.right);
        direction = Add(direction, XMFLOAT3{ 0.0f, 1.0f, 0.0f }, keys.up);    // Q / E: straight down and up, as Unreal does
        const float length = Length(direction);
        if (length < 1e-5f || dt <= 0.0f) return;
        StopGlide();
        const float step = m_MoveSpeed * (keys.fast ? fastMultiplier : 1.0f) * dt / std::max(length, 1.0f);
        const XMFLOAT3 move{ direction.x * step, direction.y * step, direction.z * step };
        m_Position = Add(m_Position, move);
        m_Pivot = Add(m_Pivot, move);
        Apply();
    }

    void EditorCamera::Orbit(float dx, float dy)
    {
        Pull();
        if (dx == 0.0f && dy == 0.0f) return;
        LeaveAxisView();
        StopGlide();
        // the camera and the pivot as one rigid body turned about the pivot: the offset goes into the old camera's frame and back out
        // of the new one, so an off-centre pivot keeps its place on screen (no snap) and the pitch clamp holds
        const XMMATRIX before = XMMatrixRotationRollPitchYaw(m_Pitch, m_Yaw, 0.0f);
        m_Yaw += dx * lookSensitivity;
        m_Pitch = std::clamp(m_Pitch - dy * lookSensitivity, -kPitchLimit, kPitchLimit);
        const XMMATRIX after = XMMatrixRotationRollPitchYaw(m_Pitch, m_Yaw, 0.0f);
        const XMFLOAT3 offset = Sub(m_Position, m_Pivot);
        XMFLOAT3 turned;
        XMStoreFloat3(&turned, XMVector3TransformNormal(XMLoadFloat3(&offset), XMMatrixTranspose(before) * after));
        m_Position = Add(m_Pivot, turned);
        Apply();
    }

    void EditorCamera::Pan(float dx, float dy, float viewportHeight)
    {
        Pull();
        if ((dx == 0.0f && dy == 0.0f) || viewportHeight < 1.0f) return;
        StopGlide();
        const Camera& c = *m_Camera;
        float metresPerPixel;
        if (c.IsOrthographic())
            metresPerPixel = c.GetOrthographicHeight() / viewportHeight;
        else
        {
            const float depth = std::max(Dot(Sub(m_Pivot, m_Position), Forward(m_Pitch, m_Yaw)), 0.5f);   // the pivot's depth
            metresPerPixel = 2.0f * depth * std::tan(c.GetFieldOfView() * 0.5f) / viewportHeight;
        }
        // the picture follows the mouse: the camera goes the other way
        const XMFLOAT3 sideways = Add(XMFLOAT3{ 0.0f, 0.0f, 0.0f }, ScreenRight(m_Yaw), -dx * metresPerPixel);
        const XMFLOAT3 total = Add(sideways, ScreenUp(m_Pitch, m_Yaw), dy * metresPerPixel);
        m_Position = Add(m_Position, total);
        m_Pivot = Add(m_Pivot, total);
        Apply();
    }

    void EditorCamera::Dolly(float pixels)
    {
        Pull();
        if (pixels == 0.0f) return;
        StopGlide();
        const float scale = std::exp(-pixels * 0.005f);
        if (m_Camera->IsOrthographic())
        {
            m_Camera->SetOrthographic(true, std::clamp(m_Camera->GetOrthographicHeight() * scale, 0.01f, 100000.0f));
            return;
        }
        const XMFLOAT3 offset = Sub(m_Position, m_Pivot);
        const float length = Length(offset);
        if (length < 1e-4f) return;
        const float next = std::max(length * scale, 0.05f);
        m_Position = Add(m_Pivot, offset, next / length);
        Apply();
    }

    void EditorCamera::ZoomToward(const XMFLOAT3& point, float wheel)
    {
        Pull();
        if (wheel == 0.0f) return;
        StopGlide();
        const float keep = std::pow(0.85f, wheel);            // of the distance to the point: 0.85 a notch in, 1 / 0.85 a notch out
        const XMFLOAT3 forward = Forward(m_Pitch, m_Yaw);
        const XMFLOAT3 before = m_Position;
        if (m_Camera->IsOrthographic())
        {
            // no distance in an orthographic view: the picture's height shrinks, and the point under the cursor stays under it
            const float height = std::clamp(m_Camera->GetOrthographicHeight() * keep, 0.01f, 100000.0f);
            const float k = height / m_Camera->GetOrthographicHeight();
            const XMFLOAT3 d = Sub(m_Position, point);
            const float along = Dot(d, forward);
            const XMFLOAT3 lateral = Add(d, forward, -along);
            m_Position = Add(Add(point, forward, along), lateral, k);
            m_Camera->SetOrthographic(true, height);
        }
        else
            m_Position = Add(point, Sub(m_Position, point), keep);
        const XMFLOAT3 moved = Sub(m_Position, before);
        if (m_Camera->IsOrthographic()) m_Pivot = Add(m_Pivot, moved);
        else if (Dot(Sub(m_Pivot, m_Position), forward) < 0.25f)          // went up to (or past) the pivot: it goes ahead again
            m_Pivot = Add(m_Position, forward, std::max(0.25f, Length(Sub(point, m_Position))));
        Apply();
    }

    // ---- framing -------------------------------------------------------------------------------------------------------------

    void EditorCamera::Frame(const XMFLOAT3& center, float radius, float glideSeconds)
    {
        Pull();
        radius = std::max(radius, 0.05f);
        // keep the way it looks and back off along it, but never past the far plane (something as big as a terrain would vanish):
        // then look down on it from above instead, close enough to work on
        float distance = std::max(radius * 3.0f, 2.0f);
        float pitch = m_Pitch;
        const float reach = m_Camera->GetFarPlane() * 0.45f;
        if (distance > reach && !m_Camera->IsOrthographic())
        {
            distance = reach;
            pitch = std::min(pitch, -0.6f);                                // at least ~35 degrees down
        }
        const bool ortho = m_Camera->IsOrthographic();
        const float back = ortho ? m_Camera->GetFarPlane() * 0.5f : distance;
        const XMFLOAT3 target = Add(center, Forward(pitch, m_Yaw), -back);

        m_Pivot = center;
        m_GlideFrom = m_Position;       m_GlideTo = target;
        m_GlideFromPitch = m_Pitch;     m_GlideToPitch = pitch;
        m_GlideFromOrtho = m_Camera->GetOrthographicHeight();
        m_GlideToOrtho = ortho ? radius * 2.4f : m_GlideFromOrtho;
        m_GlideTime = 0.0f;
        m_GlideDuration = std::max(glideSeconds, 0.0f);
        if (m_GlideDuration <= 0.0f)
        {
            m_GlideDuration = 1.0f;     // (Update with a whole glide's time: lands at once)
            Update(1.0f);
        }
    }

    void EditorCamera::Update(float dt)
    {
        if (!IsGliding()) return;
        m_GlideTime = std::min(m_GlideTime + std::max(dt, 0.0f), m_GlideDuration);
        const float s = m_GlideTime / m_GlideDuration;
        const float t = 1.0f - (1.0f - s) * (1.0f - s) * (1.0f - s);       // ease out: fast, then settling
        m_Position = { Lerp(m_GlideFrom.x, m_GlideTo.x, t), Lerp(m_GlideFrom.y, m_GlideTo.y, t), Lerp(m_GlideFrom.z, m_GlideTo.z, t) };
        m_Pitch = Lerp(m_GlideFromPitch, m_GlideToPitch, t);
        if (m_Camera->IsOrthographic()) m_Camera->SetOrthographic(true, Lerp(m_GlideFromOrtho, m_GlideToOrtho, t));
        Apply();
        if (m_GlideTime >= m_GlideDuration) StopGlide();
    }

    // ---- views ---------------------------------------------------------------------------------------------------------------

    void EditorCamera::SetView(View view)
    {
        Pull();
        StopGlide();
        if (view == View::Perspective)
        {
            m_View = View::Perspective;
            SetOrthographic(false);
            return;
        }
        // the height the perspective view shows at the pivot: switching keeps the size things have on screen
        const Camera& c = *m_Camera;
        const float height = c.IsOrthographic() ? c.GetOrthographicHeight()
                                                : 2.0f * std::max(DistanceToPivot(), 1.0f) * std::tan(c.GetFieldOfView() * 0.5f);
        switch (view)
        {
        case View::Top:    m_Pitch = -XM_PIDIV2; m_Yaw = XM_PI;      break;   // looking down: +X right, +Z up the screen (a map)
        case View::Bottom: m_Pitch =  XM_PIDIV2; m_Yaw = XM_PI;      break;   // looking up: +X right
        case View::Front:  m_Pitch = 0.0f;       m_Yaw = XM_PI;      break;   // looking along +Z
        case View::Back:   m_Pitch = 0.0f;       m_Yaw = 0.0f;       break;   // along -Z
        case View::Right:  m_Pitch = 0.0f;       m_Yaw = XM_PIDIV2;  break;   // from +X, looking along -X
        case View::Left:   m_Pitch = 0.0f;       m_Yaw = -XM_PIDIV2; break;
        default: break;
        }
        m_View = view;
        m_Position = Add(m_Pivot, Forward(m_Pitch, m_Yaw), -m_Camera->GetFarPlane() * 0.5f);   // far back: nothing in front of the pivot is cut
        m_Camera->SetOrthographic(true, height);
        Apply();
    }

    void EditorCamera::SetOrthographic(bool orthographic)
    {
        Pull();
        Camera& c = *m_Camera;
        if (orthographic == c.IsOrthographic()) return;
        StopGlide();
        const XMFLOAT3 forward = Forward(m_Pitch, m_Yaw);
        const float halfTan = std::tan(c.GetFieldOfView() * 0.5f);
        if (orthographic)
        {
            const float height = 2.0f * std::max(DistanceToPivot(), 1.0f) * halfTan;
            m_Position = Add(m_Pivot, forward, -c.GetFarPlane() * 0.5f);
            c.SetOrthographic(true, height);
        }
        else
        {
            if (m_View != View::Perspective) m_View = View::Perspective;
            const float distance = std::max(c.GetOrthographicHeight() / (2.0f * halfTan), 0.5f);   // as big on screen as it was
            m_Position = Add(m_Pivot, forward, -distance);
            c.SetOrthographic(false);
        }
        Apply();
    }

    bool EditorCamera::IsOrthographic() const { return m_Camera->IsOrthographic(); }
}
