#include "dxpch.h"
#include "ShortcutsWindow.h"
#include "EditorTheme.h"
#include "imgui.h"

namespace DXEngine
{
    void ShortcutsWindow::OnImGui(bool* open)
    {
        if (!*open) return;
        ImGui::SetNextWindowSize(ImVec2(560.0f * EditorTheme::Scale(), 0.0f), ImGuiCond_Appearing);
        if (ImGui::Begin("Keyboard shortcuts", open, ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_AlwaysAutoResize))
        {
            static const struct { const char* keys; const char* what; } kRows[] = {
                { "Right drag + W A S D", "Fly the camera;  Q: down,  E: up,  Shift: faster" },
                { "Mouse wheel while flying", "Change the fly speed" },
                { "Right click (viewport)", "The viewport menu: create, frame, views" },
                { "Alt + left drag", "Orbit around the selection (or what is under the cursor)" },
                { "Middle drag", "Pan: the picture follows the mouse" },
                { "Alt + right drag", "Dolly toward the pivot" },
                { "Mouse wheel", "Zoom toward what is under the cursor" },
                { "F", "Glide to the selection" },
                { "Numpad 1  3  7  (Ctrl: the other side)", "Front / right / top view (orthographic);  Numpad 5: orthographic on / off" },
                { "Ctrl + Shift + F", "Align the selection to the view (it goes where the view is, looking where it looks)" },
                { "Ctrl + Shift + P", "Pilot the selection (moving the view moves it); again: Eject" },
                { "Left click", "Select the object under the cursor" },
                { "Left click on a scattered thing", "Choose that one: gizmo, Delete, Ctrl+D and End are about it;  Esc lets go" },
                { "End   (Shift: Drop to rest)", "The selection falls straight down onto what is under it;  Shift: it tumbles until it lies still" },
                { "Ctrl / Shift + click", "Add to the selection (Ctrl: take out); in the hierarchy Shift selects a range" },
                { "Left drag (viewport)", "Select everything inside the box" },
                { "Ctrl + A", "Select all (Content Browser: every tile shown; there too: Ctrl or Shift + click, or draw a box)" },
                { "Q  W  E  R", "Select / move / rotate / scale tool (and back to Select mode)" },
                { "Shift + 1  2  3  4  5  6", "Select / Landscape / Scatter / Water / Rock / Path mode (or the mode bar over the viewport)" },
                { "T", "Landscape mode on / off (a terrain is selected)" },
                { "1 .. 7  (Landscape, Sculpt)", "Raise, Lower, Smooth, Flatten, Roughen, Erode, Hole;  Shift: the other way" },
                { "1 .. 8  (Landscape, Paint)", "The texture layer the brush paints" },
                { "1 .. 7  (Scatter)", "Paint, Erase, Reset, Place one, Select, Reapply, Replace;  Shift: the other way;  Ctrl + click: cover that object too" },
                { "[ ]  or  Ctrl + wheel", "Brush smaller / bigger;  in Water mode: lake depth, river width;  in Path mode: width" },
                { "Drag a point  (Path)", "Moves it along the ground;  Ctrl: up and down;  Shift: level;  C: a corner;  O: a ring;  Del: removes it;  Enter: done" },
                { "Enter  (Water)", "Done with a river's course;  Del removes its chosen point" },
                { "F", "Frame the selection" },
                { "F2", "Rename (Hierarchy; Content Browser: the file or folder)" },
                { "Ctrl + Z  /  Ctrl + Y", "Undo / redo (Ctrl + Shift + Z also redoes)" },
                { "Ctrl + D", "Duplicate" },
                { "Delete", "Delete (Content Browser: the files or folders, into the Recycle Bin)" },
                { "Ctrl + B", "Build the project's own C++ (Tools > Code)" },
                { "F1", "Play / Stop (Stop puts the scene back as it was)" },
                { "Esc", "Back to Select mode;  in Select mode: quit (not while typing in a field)" },
            };
            if (ImGui::BeginTable("##shortcuts", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_PadOuterX))
            {
                ImGui::TableSetupColumn("keys", ImGuiTableColumnFlags_WidthFixed, 210.0f * EditorTheme::Scale());
                ImGui::TableSetupColumn("what", ImGuiTableColumnFlags_WidthStretch);
                for (const auto& r : kRows)
                {
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0);
                    ImGui::TextColored(EditorTheme::Colors().accent, "%s", r.keys);
                    ImGui::TableSetColumnIndex(1);
                    ImGui::TextUnformatted(r.what);
                }
                ImGui::EndTable();
            }
        }
        ImGui::End();
    }
}
