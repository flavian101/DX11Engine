#include "dxpch.h"
#include "editor/ScatterPresets.h"
#include "editor/AssetPicker.h"
#include "editor/EditorContext.h"
#include "assets/AssetIds.h"
#include "assets/AssetNames.h"
#include "core/Log.h"
#include "scene/scatter/ScatterPreset.h"
#include "scene/SceneSerializer.h"

#include "imgui.h"
#include <cstring>
#include <filesystem>
#include <fstream>

namespace DXEngine
{
    namespace
    {
        std::filesystem::path FileOf(const EditorContext& ctx, const std::string& stored)
        {
            const std::string path = AssetNames::FromStoredPath(stored, ctx.projectRoot);
            return std::filesystem::path(std::u8string(path.begin(), path.end()));
        }
    }

    std::string ScatterPresets::PathOf(const std::string& name)
    {
        std::string base = name;
        for (char& c : base) if (std::strchr("<>:\"/\\|?*", c) || static_cast<unsigned char>(c) < 32) c = '_';
        while (!base.empty() && (base.back() == ' ' || base.back() == '.')) base.pop_back();       // (Windows drops these from a file's name)
        return "assets/scatter/" + (base.empty() ? std::string("Scatter") : base) + ScatterPreset::kExtension;
    }

    bool ScatterPresets::Use(EditorContext& ctx, ScatterComponent& s, const std::string& stored, bool replace)
    {
        m_Message.clear();
        if (!ctx.makeBridge) return false;
        const ScatterPreset::Read read = ScatterPreset::Load(*ctx.makeBridge(), stored);
        for (const std::string& w : read.warnings) Log::Warning("Scatter", w);
        if (!read.ok)
        {
            Log::Warning("Scatter", read.error);
            m_Message = "That preset could not be used: " + read.error + ".";
            return false;
        }
        const size_t added = ScatterPreset::Use(s, read.items, replace);
        if (added < read.items.size())
            m_Message = "A Scatter has room for " + std::to_string(ScatterComponent::kMaxItems) + " items: " + std::to_string(read.items.size() - added) + " of the preset's were left out.";
        else if (!read.warnings.empty()) m_Message = "Something in that preset could not be used (the Console says what).";
        if (added || replace) ctx.MarkEdited();
        return added > 0;
    }

    bool ScatterPresets::Save(EditorContext& ctx, const ScatterComponent& s, const std::string& stored)
    {
        m_Message.clear();
        if (!ctx.makeBridge) return false;
        const ScatterPreset::Written written = ScatterPreset::ToText(s, *ctx.makeBridge());
        for (const std::string& w : written.warnings) Log::Warning("Scatter", w);
        if (written.items == 0) { m_Message = "There is nothing to save: every item is an object of this scene."; return false; }
        const std::filesystem::path file = FileOf(ctx, stored);
        std::error_code ec;
        std::filesystem::create_directories(file.parent_path(), ec);
        const std::u8string path = file.generic_u8string();
        const std::string text = AssetIds(ctx.projectRoot).Stamp(written.text, std::string(path.begin(), path.end()));
        std::ofstream out(file, std::ios::binary | std::ios::trunc);
        out << text;
        out.close();
        if (!out)
        {
            Log::Error("Scatter", "the preset '" + stored + "' could not be written");
            m_Message = "The preset could not be written.";
            return false;
        }
        Log::Info("Scatter", "saved the preset '" + stored + "'");
        m_Message = "Saved as " + stored + ".";
        if (!written.leftOut.empty())
        {
            m_Message += " Left out, because it only means something in this scene:";
            for (size_t i = 0; i < written.leftOut.size(); ++i) m_Message += (i ? "; " : " ") + written.leftOut[i];
            m_Message += ".";
        }
        return true;
    }

    bool ScatterPresets::Menu(EditorContext& ctx, ScatterComponent& s, bool replace)
    {
        AssetPicker::Options options;
        options.kind = AssetPicker::Kind::Scatter;
        options.importFolder = "scatter";
        std::string chosen;
        return AssetPicker::MenuItems(options, chosen) && Use(ctx, s, chosen, replace);
    }

    bool ScatterPresets::SaveForm(EditorContext& ctx, const ScatterComponent& s, const std::string& suggested)
    {
        if (ImGui::IsWindowAppearing())
        {
            std::snprintf(m_Name, sizeof m_Name, "%s", suggested.c_str());
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::TextUnformatted("Save the items as a preset");
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 16.0f);
        const bool enter = ImGui::InputTextWithHint("##name", "Name", m_Name, sizeof m_Name, ImGuiInputTextFlags_EnterReturnsTrue);
        const std::string stored = PathOf(m_Name);
        std::error_code ec;
        const bool there = std::filesystem::exists(FileOf(ctx, stored), ec);
        ImGui::TextDisabled("%s%s", stored.c_str(), there ? "\nThere is one of that name already." : "");
        ImGui::BeginDisabled(m_Name[0] == 0);
        // (Enter alone does not write over another preset)
        const bool save = ImGui::Button(there ? "Replace it" : "Save preset") || (enter && !there && m_Name[0] != 0);
        ImGui::EndDisabled();
        if (!save) return false;
        const bool saved = Save(ctx, s, stored);
        ImGui::CloseCurrentPopup();
        return saved;
    }
}
