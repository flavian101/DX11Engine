#include "dxpch.h"
#include "TitleBar.h"
#include "EditorTheme.h"
#include "RHI/GraphicsDevice.h"
#include "platform/windows/ProgramIcon.h"
#include "platform/windows/Window.h"
#include <cmath>

#include "imgui_internal.h"      // which window is under the mouse, the open menus

namespace DXEngine
{
    using Button = TitleBarFrame::Button;

    namespace
    {
        constexpr float kHeight = 36.0f, kButton = 46.0f, kLogo = 20.0f, kGlyph = 10.0f;      // at scale 1

        float ButtonWidth() { return std::round(kButton * EditorTheme::Scale()); }      // (whole pixels: they lie edge to edge)

        RECT Box(float left, float top, float right, float bottom)
        {
            return { static_cast<LONG>(std::floor(left)), static_cast<LONG>(std::floor(top)), static_cast<LONG>(std::ceil(right)), static_cast<LONG>(std::ceil(bottom)) };
        }

        void Glyph(ImDrawList* list, Button button, bool maximised, ImVec2 centre, float size, ImU32 colour)
        {
            const float h = std::floor(size * 0.5f);
            const ImVec2 c(std::floor(centre.x) + 0.5f, std::floor(centre.y) + 0.5f);
            const float line = (std::max)(1.0f, size / kGlyph);
            switch (button)
            {
            case Button::Minimise:
                list->AddLine(ImVec2(c.x - h, c.y), ImVec2(c.x + h + 1.0f, c.y), colour, line);
                break;
            case Button::Maximise:
                if (!maximised) { list->AddRect(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), colour, 1.5f, 0, line); break; }
                {
                    // two of them: the window goes back to its size from before
                    const float back = std::floor(size * 0.2f);
                    list->AddRect(ImVec2(c.x - h, c.y - h + back), ImVec2(c.x + h - back, c.y + h), colour, 1.5f, 0, line);
                    const ImVec2 behind[] = { { c.x - h + back, c.y - h }, { c.x + h, c.y - h }, { c.x + h, c.y + h - back } };
                    list->AddPolyline(behind, 3, colour, 0, line);
                }
                break;
            case Button::Close:
                list->AddLine(ImVec2(c.x - h, c.y - h), ImVec2(c.x + h, c.y + h), colour, line);
                list->AddLine(ImVec2(c.x - h, c.y + h), ImVec2(c.x + h, c.y - h), colour, line);
                break;
            default: break;
            }
        }
    }

    float TitleBar::Height() { return std::floor(kHeight * EditorTheme::Scale()); }

    TitleBarFrame::Layout TitleBar::Nothing()
    {
        TitleBarFrame::Layout none;
        none.height = 0;
        return none;
    }

    TitleBar::State TitleBar::StateOf(Window* window)
    {
        State state;
        const TitleBarFrame* frame = window ? window->GetTitleBar() : nullptr;
        state.buttons = frame && !window->IsFullScreen();
        if (!state.buttons) return state;
        state.maximised = window->IsMaximised();
        state.inFront = GetForegroundWindow() == window->GetHwnd();
        state.hovered = frame->Hovered();
        state.pressed = frame->Pressed();
        return state;
    }

    void TitleBar::Tell(Window* window, const TitleBarFrame::Layout& drawn)
    {
        if (TitleBarFrame* frame = window ? window->GetTitleBar() : nullptr) frame->SetLayout(drawn);
    }

    void TitleBar::UseLogo(RHI::IGraphicsDevice& device)
    {
        const uint32_t side = static_cast<uint32_t>(std::lround(kLogo * EditorTheme::Scale()));
        if (side == m_LogoSide) return;                  // (also when there was none)
        m_LogoSide = side;
        m_Logo.reset();
        const std::vector<uint8_t> pixels = ProgramIcon::OfThisProgram(side);
        if (pixels.empty()) return;
        RHI::TextureDesc desc;
        desc.width = desc.height = side;
        desc.initialData = pixels.data();
        desc.debugName = "Logo";
        try { m_Logo = device.CreateTexture(desc); }
        catch (const std::exception&) {}                 // a bar without a logo is one, too
    }

    bool TitleBar::Begin(const State& state)
    {
        m_State = state;
        m_Drawn = Nothing();
        // as high as it should be, with everything in its middle; what is put into it has the editor's usual sizes
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(ImGui::GetStyle().FramePadding.x, (Height() - ImGui::GetFontSize()) * 0.5f));
        const bool open = ImGui::BeginMainMenuBar();
        ImGui::PopStyleVar();
        if (!open) return false;

        const float scale = EditorTheme::Scale();
        const ImVec2 at = ImGui::GetWindowPos();
        m_Left = 8.0f * scale;
        m_Right = ImGui::GetWindowWidth() - (m_State.buttons ? 3.0f * ButtonWidth() : 0.0f);
        if (m_Logo)
        {
            const float side = static_cast<float>(m_LogoSide), x = std::floor(at.x + 10.0f * scale), y = std::floor(at.y + (Height() - side) * 0.5f);
            ImGui::GetWindowDrawList()->AddImage(ImTextureRef(static_cast<ImTextureID>(reinterpret_cast<uintptr_t>(m_Logo->GetNativeHandle()))), ImVec2(x, y), ImVec2(x + side, y + side));
            m_Left = x - at.x + side + 8.0f * scale;
        }
        ImGui::SetCursorPosX(m_Left);
        return true;
    }

    void TitleBar::Keep()
    {
        const ImVec2 at = ImGui::GetWindowPos();
        m_Drawn.kept.push_back(Box(ImGui::GetItemRectMin().x, at.y, ImGui::GetItemRectMax().x, at.y + Height()));
    }

    void TitleBar::KeepSoFar()
    {
        const ImVec2 at = ImGui::GetWindowPos();
        m_Drawn.kept.push_back(Box(at.x + m_Left, at.y, at.x + ImGui::GetCursorPosX(), at.y + Height()));
    }

    void TitleBar::End()
    {
        const ImVec2 at = ImGui::GetWindowPos();
        if (m_State.buttons)
        {
            m_Drawn.height = static_cast<int>(at.y + Height());
            DrawButtons();
            // A click beside an open menu closes it, and one on a panel that lies over the bar is the panel's. (Beside a question that waits for its answer there is
            // nothing to close: the window can be moved.)
            const ImGuiContext& g = *ImGui::GetCurrentContext();
            const bool menu = ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup) && !ImGui::GetTopMostPopupModal();
            const float mouse = ImGui::GetIO().MousePos.y;      // (over a panel further down it says nothing about the bar)
            const bool under = mouse >= at.y && mouse < at.y + Height() && g.HoveredWindow && g.HoveredWindow->RootWindow != ImGui::GetCurrentWindow()->RootWindow;
            m_Drawn.moves = !menu && !under;
        }
        ImGui::EndMainMenuBar();
    }

    void TitleBar::DrawButtons()
    {
        const float scale = EditorTheme::Scale(), wide = ButtonWidth(), high = Height();
        const ImVec2 at = ImGui::GetWindowPos();
        ImDrawList* list = ImGui::GetWindowDrawList();
        ImGui::PushClipRect(at, ImVec2(at.x + ImGui::GetWindowWidth(), at.y + high), false);
        float x = at.x + m_Right;
        for (const Button button : { Button::Minimise, Button::Maximise, Button::Close })
        {
            const bool held = m_State.pressed == button, over = m_State.hovered == button && (held || m_State.pressed == Button::None);
            const bool close = button == Button::Close;
            if (over) list->AddRectFilled(ImVec2(x, at.y), ImVec2(x + wide, at.y + high), close ? (held ? IM_COL32(160, 32, 24, 255) : IM_COL32(196, 43, 28, 255))
                                                                                                 : IM_COL32(255, 255, 255, held ? 18 : 30));
            const ImU32 colour = over ? IM_COL32(255, 255, 255, 255) : ImGui::GetColorU32(m_State.inFront ? ImGuiCol_Text : ImGuiCol_TextDisabled);
            Glyph(list, button, m_State.maximised, ImVec2(x + wide * 0.5f, at.y + high * 0.5f), std::round(kGlyph * scale), colour);
            (button == Button::Minimise ? m_Drawn.minimise : close ? m_Drawn.close : m_Drawn.maximise) = Box(x, at.y, x + wide, at.y + high);
            x += wide;
        }
        ImGui::PopClipRect();
    }
}
