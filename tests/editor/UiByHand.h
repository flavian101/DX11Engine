#pragma once
// ImGui without a window, worked with the mouse and the keys: what is drawn is given ('draw'), found by its id, clicked and typed into. For the tests of a panel.
#include "UiPicture.h"
#include "editor/EditorTheme.h"
#include "imgui.h"
#include "imgui_internal.h"
#include <functional>
#include <map>
#include <string>

struct Ui
{
    std::function<void()> draw;
    std::map<ImGuiID, ImVec2> found;
    Ui()
    {
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.DisplaySize = ImVec2(1300, 760);
        io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
        io.DeltaTime = 1.0f / 60.0f;
        io.Fonts->AddFontDefault();
        DXEngine::EditorTheme::Apply(1.0f);
    }
    ~Ui() { ImGui::DestroyContext(); }

    std::string Frame(int times = 1)                                     // what is written in the last of them
    {
        std::string text;
        for (int i = 0; i < times; ++i)
        {
            ImGui::NewFrame();
            ImGui::LogToBuffer();
            draw();
            text = ImGui::GetCurrentContext()->LogBuffer.c_str();
            ImGui::LogFinish();
            ImGui::Render();
            ServiceTextures();
        }
        return text;
    }
    std::string look;                                                    // a folder: pictures go there
    void Look(const char* name) { if (!look.empty()) Picture(look + "/" + name + ".ppm"); }
    // The mouse goes there; false: that is nowhere
    bool Find(const char* window, ImGuiID id)
    {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(1295, 755);
        io.DeltaTime = 1.0f;                                             // (no double click)
        Frame();
        io.DeltaTime = 1.0f / 60.0f;
        ImGuiWindow* w = ImGui::FindWindowByName(window);
        if (!w) return false;
        if (const auto known = found.find(id); known != found.end())     // (where it was the last time, before everywhere is looked)
        {
            io.AddMousePosEvent(known->second.x, known->second.y);
            Frame(2);
            if (ImGui::GetCurrentContext()->HoveredId == id) return true;
        }
        for (float y = w->Pos.y + 4.0f; y < w->Pos.y + w->Size.y; y += 6.0f)
            for (float x = w->Pos.x + 6.0f; x < w->Pos.x + w->Size.x; x += 9.0f)
            {
                io.AddMousePosEvent(x, y);
                Frame();
                if (ImGui::GetCurrentContext()->HoveredId == id) { found[id] = ImVec2(x, y); return true; }
            }
        return false;
    }
    bool Click(const char* window, ImGuiID id)
    {
        if (!Find(window, id)) return false;
        ImGui::GetIO().AddMouseButtonEvent(0, true);
        Frame(2);
        ImGui::GetIO().AddMouseButtonEvent(0, false);
        Frame(3);
        return true;
    }
    void Key(ImGuiKey key)
    {
        ImGui::GetIO().AddKeyEvent(key, true);
        Frame(2);
        ImGui::GetIO().AddKeyEvent(key, false);
        Frame(2);
    }
    // Instead of what is in the field
    bool Type(const char* window, ImGuiID id, const char* text, bool enter = true)
    {
        if (!Click(window, id)) return false;
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiMod_Ctrl, true);
        Key(ImGuiKey_A);
        io.AddKeyEvent(ImGuiMod_Ctrl, false);
        Frame();
        io.AddInputCharactersUTF8(text);
        Frame(2);
        if (enter) Key(ImGuiKey_Enter);
        return true;
    }
    static const char* Popup() { auto& open = ImGui::GetCurrentContext()->OpenPopupStack; return open.empty() || !open.back().Window ? "" : open.back().Window->Name; }
    static ImGuiID In(ImGuiID scope, const char* label) { return ImHashStr(label, 0, scope); }
    static ImGuiID In(ImGuiID scope, int number) { return ImHashData(&number, sizeof number, scope); }
    static ImGuiID Of(const char* window) { ImGuiWindow* w = ImGui::FindWindowByName(window); return w ? w->ID : 0; }
};
