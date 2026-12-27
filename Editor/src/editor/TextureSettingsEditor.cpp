#include "dxpch.h"
#include "TextureSettingsEditor.h"
#include "EditorTheme.h"
#include "assets/AssetCatalog.h"
#include "resources/texture/TextureCache.h"
#include "resources/texture/TextureStreaming.h"
#include "imgui.h"
#include <algorithm>

namespace DXEngine
{
    namespace
    {
        std::string SizeName(uint32_t size) { return size == 0 ? std::string("As in the file") : std::to_string(size) + " px"; }

        // "1024 x 512, 0.7 MB": what a picture of this size becomes with a limit (halved until it fits, compressed when it can be)
        std::string Takes(uint32_t width, uint32_t height, uint32_t limit)
        {
            while (limit > 0 && std::max(width, height) > limit) { width = std::max(1u, width / 2); height = std::max(1u, height / 2); }
            uint32_t levels = 1;
            while ((std::max(width, height) >> levels) > 0) ++levels;
            const bool compressed = TextureCache::Compression() && width % 4 == 0 && height % 4 == 0;
            const uint64_t bytes = TextureCache::BytesFrom(compressed ? RHI::TextureFormat::BC7_UNORM : RHI::TextureFormat::RGBA8_UNORM, width, height, levels, 0);
            return std::to_string(width) + " x " + std::to_string(height) + ", " + Assets::FormatBytes(bytes);
        }
    }

    bool TextureSettingsEditor::Draw(const std::string& picture, uint32_t width, uint32_t height, const std::shared_ptr<RHI::IGraphicsDevice>& device)
    {
        if (picture != m_Path)
        {
            m_Path = picture;
            m_Problems.clear();
            m_Error.clear();
            m_Edit = m_Saved = TextureSettings::LoadFor(picture, &m_Problems);
        }
        const EditorTheme::Palette& c = EditorTheme::Colors();
        bool saved = false;
        ImGui::PushID("texture_settings");
        if (!ImGui::CollapsingHeader("Texture settings", ImGuiTreeNodeFlags_DefaultOpen)) { ImGui::PopID(); return false; }

        ImGui::TextColored(c.textDim, "Largest size");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::BeginCombo("##maxsize", SizeName(m_Edit.maxSize).c_str()))
        {
            for (uint32_t size : TextureSettings::kSizes)
                if (ImGui::Selectable(SizeName(size).c_str(), m_Edit.maxSize == size)) m_Edit.maxSize = size;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A larger picture is made smaller wherever it is used: less memory on the graphics card, less sharp up close.\n"
                              "The file itself stays as it is. A model's import settings may limit its pictures further.");
        if (width > 0 && height > 0)
        {
            ImGui::TextColored(c.textDim, "On the graphics card");
            ImGui::TextUnformatted(Takes(width, height, m_Edit.maxSize).c_str());
        }

        const auto warn = [&](const std::string& text)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
            ImGui::TextWrapped("%s", text.c_str());
            ImGui::PopStyleColor();
        };
        for (const std::string& p : m_Problems) warn(TextureSettings::FileFor(m_Path) + ": " + p);
        if (!m_Error.empty()) warn(m_Error);

        ImGui::Spacing();
        ImGui::BeginDisabled(!HasChanges());
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button("Apply", ImVec2(half, 0.0f)))
        {
            m_Error.clear();
            if (TextureSettings::SaveFor(m_Path, m_Edit, &m_Error))
            {
                m_Saved = m_Edit;
                m_Problems.clear();                         // the file is ours now
                if (device) TextureStreaming::ReadAgain(device, m_Path);
                saved = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert", ImVec2(half, 0.0f))) m_Edit = m_Saved;
        ImGui::EndDisabled();
        ImGui::PopID();
        return saved;
    }
}
