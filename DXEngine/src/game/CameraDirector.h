#pragma once
#include "scene/Scene.h"
#include <DirectXMath.h>

namespace DXEngine
{
    class Camera;

    // ==================================================================
    // CameraDirector: which scene camera the game looks through, and the move from one to the next (Unreal's PlayerCameraManager
    // with view-target blends, Unity's Cinemachine brain). Every frame it picks the camera with the highest priority
    // (CameraComponent::EffectivePriority, a tie to the one created first); when that changes, the view blends from where it was to
    // the new camera over the new camera's blendSeconds (smoothstep; 0 = a cut). Game.exe and the editor's Play both use one.
    //
    //     director.Reset();                                  // the game starts: the first pick is a cut
    //     ... each frame, after TransformSystem::Update:
    //     if (director.Update(scene, dt, view)) renderer.BeginScene(view);   // false: the scene has no camera
    // ==================================================================
    class CameraDirector
    {
    public:
        // The camera the game looks through now (no blending): invalid when the scene has none.
        static Entity Pick(Scene& scene);

        // Picks, blends and writes the view into 'camera' (its aspect ratio is kept: it is the window's). False, and the camera
        // untouched, when the scene has no camera.
        bool Update(Scene& scene, float deltaSeconds, Camera& camera);

        void Reset();                                       // forget the last view: the next pick is a cut
        Entity Current() const { return m_Current; }       // the camera picked last (it may since have been destroyed)
        bool IsBlending() const { return m_BlendSeconds > 0.0f; }

    private:
        struct View
        {
            DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
            float pitch = 0.0f, yaw = 0.0f;                 // radians, as the renderer's Camera turns
            float fov = 1.0f;                               // radians
            bool  orthographic = false;
            float orthoHeight = 10.0f;
        };
        static View Read(const Camera& camera);
        static void Write(const View& view, Camera& camera);

        Entity m_Current;
        bool   m_HasView = false;
        View   m_Last;                                      // what the last frame showed
        View   m_From;                                      // where the blend started
        float  m_Blend = 0.0f, m_BlendSeconds = 0.0f;       // seconds into it, and its length (0: none going on)
    };
}
