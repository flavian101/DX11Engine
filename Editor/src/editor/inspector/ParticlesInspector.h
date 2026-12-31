#pragma once
#include "scene/Components.h"

namespace DXEngine
{
    // The "Particle emitter" section of the Inspector (roadmap P3): everything an effect is made of, with a live preview. The edit scene plays the
    // effect while it is edited (the editor runs ParticleSystem every frame), so a slider is judged by looking at the viewport, not by a number.
    //
    //   - a transport row: Play / Pause, Restart, the preview speed, and what the simulation holds right now (alive / max, dropped)
    //   - presets: Campfire and Smoke replace the settings (the position stays)
    //   - Emission, Motion, Shape, Over lifetime (the size and alpha curves and the colour gradient, each with a small plot) and Appearance
    //
    // Every edit writes the component and calls MarkChanged(), so the running effect takes the new numbers without restarting; a new seed and
    // the Restart button start the effect again. Returns true in the frame the SETTINGS were edited (the caller then marks the scene as edited, for
    // undo). The section's header is the Inspector's (ComponentEditor); this draws what is under it.
    bool DrawParticleEmitterBody(ParticleEmitterComponent& emitter, ParticleEmitterRuntime& now);

    // For tests: draw every sub heading open, so all the widgets of the section are submitted in one frame (the user opens them one by one).
    // ImGui's own assertions (ids, Begin/End and Push/Pop pairs) are the test's oracle. Nothing else sets it.
    inline bool g_particleInspectorOpensEveryGroup = false;
}
