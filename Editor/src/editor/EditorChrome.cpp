#include "dxpch.h"
#include "EditorChrome.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "EditorCamera.h"
#include "camera/Camera.h"
#include "renderer/Renderer.h"
#include "renderer/Core/RenderTypes.h"
#include <algorithm>

#include "imgui.h"
#include "imgui_internal.h"      // BeginViewportSideBar, SeparatorEx

namespace DXEngine
{
    namespace EditorChrome
    {
        void FormatStats(char* out, size_t size, float fps, size_t entities, unsigned drawCalls, unsigned triangles)
        {
            auto thousands = [](unsigned v, char* buf, size_t n)       // 1234567 -> "1,234,567"
            {
                char raw[32];
                snprintf(raw, sizeof(raw), "%u", v);
                const size_t len = strlen(raw);
                size_t o = 0;
                for (size_t i = 0; i < len && o + 2 < n; ++i)
                {
                    buf[o++] = raw[i];
                    const size_t left = len - 1 - i;
                    if (left > 0 && left % 3 == 0) buf[o++] = ',';
                }
                buf[o] = '\0';
            };
            char tris[32];
            thousands(triangles, tris, sizeof(tris));
            snprintf(out, size, "%.0f FPS    %zu entities    %u draws    %s tris", fps, entities, drawCalls, tris);
        }

        namespace
        {
            void Divider()
            {
                ImGui::SameLine();
                ImGui::SeparatorEx(ImGuiSeparatorFlags_Vertical, 1.0f);
                ImGui::SameLine();
            }
        }

        ToolbarResult DrawToolbar(EditorContext& ctx)
        {
            ToolbarResult result;
            ImGuiViewport* viewport = ImGui::GetMainViewport();
            const float scale = EditorTheme::Scale();
            const float height = ImGui::GetFrameHeight() + 14.0f * scale;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10.0f * scale, 7.0f * scale));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.125f, 0.132f, 0.152f, 1.0f));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
            if (ImGui::BeginViewportSideBar("##EditorToolbar", viewport, ImGuiDir_Up, height, flags))
            {
                GizmoSettings& g = ctx.gizmoSettings;
                const bool gizmo = ctx.gizmo && ctx.gizmo->IsAvailable();

                // ---- tools
                if (EditorIcons::Button("##select", Icon::Select, g.operation == GizmoOperation::None, "Select  (Q)"))
                    g.operation = GizmoOperation::None;
                ImGui::SameLine();
                ImGui::BeginDisabled(!gizmo);
                if (EditorIcons::Button("##move", Icon::Move, g.operation == GizmoOperation::Translate, "Move  (W)"))
                    g.operation = GizmoOperation::Translate;
                ImGui::SameLine();
                if (EditorIcons::Button("##rotate", Icon::Rotate, g.operation == GizmoOperation::Rotate, "Rotate  (E)"))
                    g.operation = GizmoOperation::Rotate;
                ImGui::SameLine();
                if (EditorIcons::Button("##scale", Icon::Scale, g.operation == GizmoOperation::Scale, "Scale  (R)"))
                    g.operation = GizmoOperation::Scale;

                // ---- space and snapping
                Divider();
                const bool world = g.space == GizmoSpace::World;
                if (ImGui::Button(world ? "World" : "Local", ImVec2(62.0f * scale, 0.0f)))
                    g.space = world ? GizmoSpace::Local : GizmoSpace::World;
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Gizmo space: world axes or the object's own axes\n(scaling always uses the object's axes)");
                ImGui::SameLine();
                ImGui::Checkbox("Snap", &g.snap);
                if (g.snap)
                {
                    ImGui::SameLine();
                    ImGui::SetNextItemWidth(84.0f * scale);
                    switch (g.operation)
                    {
                    case GizmoOperation::Rotate: ImGui::DragFloat("##step", &g.rotateSnapDegrees, 0.5f, 1.0f, 90.0f, "%.0f deg"); break;
                    case GizmoOperation::Scale:  ImGui::DragFloat("##step", &g.scaleSnap, 0.01f, 0.01f, 10.0f, "%.2f"); break;
                    default:                     ImGui::DragFloat("##step", &g.translateSnap, 0.05f, 0.01f, 100.0f, "%.2f m"); break;
                    }
                }
                ImGui::SameLine();
                ImGui::Checkbox("Surface", &g.surface);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Move on surfaces: while moving, what is selected rests on whatever is under the mouse\n"
                                      "(the ground, a rock, a step) instead of following the handle.\n"
                                      "Off: hold Shift while moving to do it once.\n"
                                      "Hold V while moving: its nearest corner goes onto the corner under the mouse.\n"
                                      "End: drop what is selected onto what is under it.");
                ImGui::SameLine();
                ImGui::Checkbox("Align", &g.alignToSurface);
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("Align to surface: moving on surfaces and dropping to the ground (End)\n"
                                      "also turn it so it stands square to the surface (a rock on a slope)");
                ImGui::EndDisabled();
                if (!gizmo)
                {
                    ImGui::SameLine();
                    ImGui::TextDisabled("(no gizmo)");
                }
                Divider();
                if (EditorIcons::Button("##measure", Icon::Ruler, ctx.measure.IsActive(), "Measure  (M): click two points in the viewport for each distance, in metres"))
                    ctx.measure.Toggle();
                ImGui::SameLine();
                if (EditorIcons::Button("##metregrid", Icon::Grid, ctx.metreGrid, "Metre grid  (G): a line every metre, every 10 m further out, at the foot of the selection"))
                    ctx.metreGrid = !ctx.metreGrid;
                ImGui::SameLine();
                // what the viewport draws over the scene (the outline, bounds, the grid; the icons come with them)
                if (EditorIcons::Button("##show", Icon::Eye, false, "Show: what the viewport draws over the scene"))
                    ImGui::OpenPopup("##viewportshow");
                if (ImGui::BeginPopup("##viewportshow"))
                {
                    ImGui::TextDisabled("Selection");
                    ImGui::SetNextItemWidth(120.0f * scale);
                    ImGui::SliderFloat("Outline width", &ctx.outline.width, 1.0f, 6.0f, "%.1f px");
                    ImGui::Checkbox("Bounding boxes", &ctx.showBounds);
                    ImGui::Checkbox("Collision", &ctx.showCollision);
                    if (ImGui::IsItemHovered())
                        ImGui::SetTooltip("What is solid while the game runs. Green: stands still, blue: moves, yellow: a Trigger (orange: somebody is in it).\nA terrain is not drawn: it is solid as it looks (its Solid switch is in the Inspector).");
                    ImGui::Separator();
                    ImGui::TextDisabled("Icons");
                    ImGui::Checkbox("Lights and reflection probes", &ctx.icons.lights);
                    ImGui::Checkbox("Cameras", &ctx.icons.cameras);
                    ImGui::Checkbox("Particle emitters", &ctx.icons.particles);
                    ImGui::Checkbox("Triggers", &ctx.icons.triggers);
                    ImGui::Checkbox("Sounds", &ctx.icons.sounds);
                    ImGui::Checkbox("Paths", &ctx.icons.paths);
                    ImGui::Checkbox("Camera preview", &ctx.cameraPreview);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("A selected camera's view, in the viewport's corner");
                    ImGui::Checkbox("Screen", &ctx.screenRects.visible);
                    if (ImGui::IsItemHovered()) ImGui::SetTooltip("The game's texts, pictures and buttons over the scene. A menu, and what waits for a Trigger, while it is selected.");
                    ImGui::Separator();
                    ImGui::Checkbox("Metre grid  (G)", &ctx.metreGrid);
                    ImGui::EndPopup();
                }
                ImGui::SameLine();
                // the editor camera: how fast it flies, how wide it sees, perspective or orthographic (Unity's camera button)
                if (ctx.camera)
                {
                    if (EditorIcons::Button("##editorcamera", Icon::Camera, ctx.camera->IsOrthographic(),
                                            "Editor camera: speed, field of view, orthographic"))
                        ImGui::OpenPopup("##editorcamerapopup");
                    if (ImGui::BeginPopup("##editorcamerapopup"))
                    {
                        EditorCamera& editorCamera = *ctx.camera;
                        Camera& camera = *editorCamera.GetCamera();
                        ImGui::TextDisabled("Editor camera");
                        float speed = editorCamera.GetMoveSpeed();
                        ImGui::SetNextItemWidth(160.0f * scale);
                        if (ImGui::SliderFloat("Speed", &speed, 0.5f, 400.0f, "%.1f m/s", ImGuiSliderFlags_Logarithmic))
                            editorCamera.SetMoveSpeed(speed);
                        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Also the mouse wheel while flying (right button held)");
                        float fov = camera.GetFieldOfView();
                        ImGui::SetNextItemWidth(160.0f * scale);
                        if (ImGui::SliderAngle("Field of view", &fov, 20.0f, 110.0f))
                            camera.SetProjectionParams(fov, camera.GetAspectRatio(), camera.GetNearPlane(), camera.GetFarPlane());
                        bool ortho = editorCamera.IsOrthographic();
                        if (ImGui::Checkbox("Orthographic  (Numpad 5)", &ortho)) editorCamera.SetOrthographic(ortho);
                        ImGui::Separator();
                        ImGui::TextDisabled("Right drag + W A S D Q E: fly    Alt + left drag: orbit");
                        ImGui::TextDisabled("Middle drag: pan    Alt + right drag / wheel: zoom");
                        ImGui::TextDisabled("F: frame the selection    Numpad 1 / 3 / 7: front / right / top");
                        ImGui::EndPopup();
                    }
                }

                // ---- right side: display switches and play
                const float buttons = ImGui::GetFrameHeight();
                const float spacing = ImGui::GetStyle().ItemSpacing.x;
                const float group = buttons * 4.0f + spacing * 6.0f + 1.0f;
                ImGui::SameLine();
                // right aligned when there is room, otherwise after the tools: never on top of them
                ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), ImGui::GetWindowWidth() - group - ImGui::GetStyle().WindowPadding.x));

                bool wireframe = Renderer::Get().IsWireframeEnabled();
                if (EditorIcons::Button("##wire", Icon::Wireframe, wireframe, "Wireframe"))
                    Renderer::Get().EnableWireframe(!wireframe);
                ImGui::SameLine();
                RenderEnvironment env = Renderer::Get().GetEnvironment();
                if (EditorIcons::Button("##shadows", Icon::Shadow, env.shadows.enabled, "Shadows"))
                {
                    env.shadows.enabled = !env.shadows.enabled;
                    Renderer::Get().SetEnvironment(env);
                }
                ImGui::SameLine();
                if (EditorIcons::Button("##sound", ctx.soundMuted ? Icon::SoundOff : Icon::Sound, false, ctx.soundMuted ? "Sound: the editor is muted" : "Sound: how loud the editor is"))
                    ImGui::OpenPopup("##soundpopup");
                if (ImGui::BeginPopup("##soundpopup"))
                {
                    ImGui::TextDisabled("Here in the editor");
                    ImGui::Checkbox("Mute", &ctx.soundMuted);
                    float percent = ctx.soundVolume * 100.0f;
                    ImGui::SetNextItemWidth(160.0f * scale);
                    if (ImGui::SliderFloat("Volume", &percent, 0.0f, 100.0f, "%.0f %%")) ctx.soundVolume = percent * 0.01f;
                    ImGui::Separator();
                    if (ImGui::MenuItem("The game's own volumes...")) ctx.showSoundVolumes = true;
                    if (SoundEngine::Exists() && !SoundEngine::Get().IsHeard() && !SoundEngine::Get().Problem().empty()) ImGui::TextColored(EditorTheme::Colors().warning, "%s", SoundEngine::Get().Problem().c_str());
                    ImGui::EndPopup();
                }
                Divider();
                if (EditorIcons::Button("##play", Icon::Play, false, "Play: the scene fills the window and the game runs  (F1 stops it and puts the scene back)"))
                    result.playPressed = true;

                ImGui::End();
            }
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
            return result;
        }

        void DrawStatusBar(EditorContext& ctx, const char* hint)
        {
            ImGuiViewport* viewport = ImGui::GetMainViewport();
            const float scale = EditorTheme::Scale();
            const EditorTheme::Palette& pal = EditorTheme::Colors();
            const float height = ImGui::GetFrameHeight() + 4.0f * scale;

            ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f * scale, 3.0f * scale));
            ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.075f, 0.080f, 0.095f, 1.0f));
            const ImGuiWindowFlags flags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
            if (ImGui::BeginViewportSideBar("##EditorStatus", viewport, ImGuiDir_Down, height, flags))
            {
                ImGui::AlignTextToFramePadding();

                // what is selected
                Entity e = ctx.selection.Get();
                if (ctx.selection.Count() > 1)
                {
                    ImGui::Text("%zu selected", ctx.selection.Count());
                    ImGui::SameLine();
                    ImGui::TextColored(pal.textDim, "(%s)", e.Get<NameComponent>().name.c_str());
                }
                else if (e.IsValid())
                {
                    ImGui::TextUnformatted(e.Get<NameComponent>().name.c_str());
                    ImGui::SameLine();
                    ImGui::TextColored(pal.textDim, "%s%s%s%s%s",
                                       e.Has<MeshRendererComponent>() ? " mesh" : "",
                                       e.Has<LightComponent>() ? " light" : "",
                                       e.Has<ParticleEmitterComponent>() ? " particles" : "",
                                       e.Has<SkyboxComponent>() ? " sky" : "",
                                       e.Has<SoundComponent>() ? " sound" : "");
                }
                else
                    ImGui::TextColored(pal.textDim, "Nothing selected");

                // a shader that does not compile (it stays until it does; the Renderer panel has the messages)
                if (ctx.shaderErrors > 0)
                {
                    ImGui::SameLine(0.0f, 28.0f * scale);
                    ImGui::TextColored(pal.danger, "%zu shader error%s", ctx.shaderErrors, ctx.shaderErrors == 1 ? "" : "s");
                }

                // the numbers, right aligned; then the hint, only if it fits between
                char stats[160];
                const RenderStatistics& st = Renderer::Get().GetStats();
                FormatStats(stats, sizeof(stats), ImGui::GetIO().Framerate, ctx.scene ? ctx.scene->EntityCount() : 0, st.drawCalls, st.trianglesRendered);
                const float statsX = ImGui::GetWindowWidth() - ImGui::CalcTextSize(stats).x - ImGui::GetStyle().WindowPadding.x;
                ImGui::SameLine(0.0f, 28.0f * scale);
                const float cursor = ImGui::GetCursorPosX();
                if (hint && hint[0] && cursor + ImGui::CalcTextSize(hint).x + 28.0f * scale < statsX)
                {
                    ImGui::TextColored(pal.textDim, "%s", hint);
                    ImGui::SameLine();
                }
                ImGui::SetCursorPosX((std::max)(cursor, statsX));
                ImGui::TextColored(pal.textDim, "%s", stats);

                ImGui::End();
            }
            ImGui::PopStyleColor();
            ImGui::PopStyleVar();
        }
    }
}
