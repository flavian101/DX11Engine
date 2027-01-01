#pragma once
#include "../Core/FrameContext.h"
#include "renderer/ConstantBufferTypes.h"
#include "core/Uuid.h"
#include <functional>
#include <memory>
#include <vector>

namespace DXEngine
{
    class Camera;
    class Scene;
    struct ReflectionProbeComponent;
    namespace RHI { class IBuffer; class ICommandBuffer; class ITexture; }

    // How far a probe's pictures are.
    enum class ReflectionProbeState : uint8_t
    {
        Unknown,        // no such probe in the scene that is drawn, or its pictures could not be taken
        Waiting,        // for its turn, or for what is still being loaded; what it had before is still shown
        Capturing,
        Ready,
        TooMany         // over ReflectionProbeSystem::kMaxProbes: it does nothing
    };

    // ==================================================================
    // ReflectionProbeSystem: takes the pictures of the scene's Reflection probes and hands them to the shaders (ibl.hlsli).
    //
    //   Update   once a frame, after the main view: at most a few small pictures of the scene (kPictureSize, one side of a cube each), so a
    //            frame is never long. When the six sides are there they are blurred for every roughness and summed up as light, on the GPU.
    //   Upload   for every view: the probes it can see, in the order they count.
    //
    // ROUNDS. A room is lit by its own walls, and the pictures are what says how much. So they are taken kRounds times: in the first the
    // things in the box get no light from all around at all (not the sky's either: it cannot come through a wall), only what lamps, the sun
    // and a window really send in; each further round adds one more bounce. What was there before stays until the last round is done.
    //
    // The pictures belong to a probe's Uuid, not to its entity: undo and Stop make the scene anew and lose nothing.
    // They sit in one cube array, all of one size: a shader can then go from probe to probe within one draw.
    // ==================================================================
    class ReflectionProbeSystem
    {
    public:
        static constexpr uint32_t kMaxProbes = 32;       // of one scene; further ones do nothing (and say so)
        static constexpr int kFaceSize = 256;            // of what is kept
        static constexpr int kPictureSize = 2 * kFaceSize;   // of the pictures taken: averaged down, so no edge has steps
        static constexpr int kMips = 7;                  // 256 .. 4 texels: mip m is roughness m / (kMips - 1)
        static constexpr int kRounds = 3;
        static constexpr int kFacesPerRound = 6;

        // Draws the scene as 'camera' sees it, without 'hidden', and gives its linear light: kPictureSize square, RGBA16F. Null: it could not.
        using DrawPicture = std::function<RHI::ITexture*(const std::shared_ptr<Camera>& camera, const std::vector<uint32_t>& hidden)>;

        struct Frame
        {
            Scene* scene = nullptr;
            const Camera* eye = nullptr;                 // the nearest probe goes first; may be null
            float time = 0.0f;                           // seconds
            const void* sky = nullptr;                   // which sky it is: another one, and everything is taken again
            RHI::ICommandBuffer* cmd = nullptr;
            DrawPicture draw;
        };

        bool Initialize(RenderServices& services);
        void Shutdown();

        void Update(const Frame& frame);
        // All that is wanted, at once and without waiting for anything (a tool, a test). False when there was something it could not draw.
        bool CaptureNow(const Frame& frame);

        // Something in the scene changed: take them again, once nothing more has changed for a moment.
        void Request() { m_Requested = true; }
        // The pictures are gone (the graphics card was reset): all of them are taken again, and the sky is reflected until then.
        void Forget() { Release(); m_Scene = nullptr; }

        ReflectionProbeState StateOf(Uuid id) const;
        // How many are still to be taken, and whether one is under way.
        uint32_t Pending() const;

        // Fills ctx.ibl's probe part for the view in ctx (nothing at all for a scene without probes).
        void Upload(FrameContext& ctx);

        // ---- the sums, by themselves
        // The camera of one side (+X -X +Y -Y +Z -Z) of the cube seen from 'at', its picture laid out as D3D wants a cube's.
        static void AimAt(Camera& camera, int face, const DirectX::XMFLOAT3& at, float farthest);
        // A probe as the shader reads it. False: its box has no inside, or its entity no size.
        static bool Pack(const ReflectionProbeComponent& probe, const DirectX::XMFLOAT4X4& world, int layer, ReflectionProbeGPU& out);
        // The entities that are not in the pictures, with everything under them.
        static std::vector<uint32_t> WhatMoves(Scene& scene);

    private:
        struct Slot                                      // slot i is layer i + 1 of the cube array and row i + 1 of the light: 0 is where the rounds are kept
        {
            Uuid id{};
            DirectX::XMFLOAT3 place{ 0, 0, 0 };          // where the pictures are taken from
            DirectX::XMFLOAT3 takenFrom{ 0, 0, 0 };      // and where the ones it has were
            float changedAt = 0.0f;
            float takenAt = 0.0f;
            bool  captured = false;                      // it has something to show
            bool  wanted = true;                         // take them (again)
            bool  always = false;
            bool  again = false;                         // another sky came while they were taken: once more after these
            bool  lacking = false;                       // taken while another place had nothing to show yet
        };
        struct Work
        {
            int slot = -1;
            int round = 0, rounds = kRounds, face = 0;
            DirectX::XMFLOAT3 at{ 0, 0, 0 };             // where from: the same for all of them
            std::vector<uint32_t> hidden;
        };

        bool Match(const Frame& frame);                  // the slots as the scene has them now; false: there are no probes
        bool Prepare(uint32_t slots);                    // the textures, for this many
        void Release();
        bool PickNext(const Frame& frame, bool patient);
        static bool IsEmpty(const Slot& s) { return s.id && s.wanted && !s.captured; }      // it will have pictures, and has none
        void TakeLackingAgain();
        bool TakePicture(const Frame& frame);
        bool Blur(RHI::ICommandBuffer& cmd, int layer);  // false: a shader is missing
        int  LayerWhileDrawing(int slot) const;          // -1: nothing (black)

        RenderServices* m_Services = nullptr;
        const Scene* m_Scene = nullptr;                  // compared only, never followed
        const void* m_Sky = nullptr;
        std::vector<Slot> m_Slots;
        std::vector<Uuid> m_TooMany;
        Work m_Work;
        bool m_Drawing = false;                          // TakePicture is in 'draw': Upload is asked for the picture being taken
        bool m_Requested = false;
        bool m_Newer = false;                            // another sky, or something was loaded
        bool m_WasBusy = false;
        bool m_Failed = false;                           // the device refused the textures: do not ask every frame
        float m_WaitsSince = -1.0f;                      // since when some are wanted; below 0: none are

        std::shared_ptr<RHI::ITexture> m_Taken;          // the cube the pictures are copied into
        std::shared_ptr<RHI::ITexture> m_Cubes;          // [layers], blurred
        std::shared_ptr<RHI::ITexture> m_Light;          // 9 x (kMaxProbes + 1): the light from all around, a row per layer
        std::shared_ptr<RHI::IBuffer>  m_Probes;         // StructuredBuffer<ReflectionProbe>
        std::shared_ptr<RHI::IBuffer>  m_FilterConstants;
        uint32_t m_Layers = 0;
        std::vector<ReflectionProbeGPU> m_Packed;
    };
}
