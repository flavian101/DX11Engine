#include "dxpch.h"
#include "ModelImportSettingsEditor.h"
#include "EditorTheme.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelImporter.h"
#include "imgui.h"
#include <cstdio>

namespace DXEngine
{
    namespace
    {
        constexpr ModelImportSettings::Unit kUnits[] = {
            ModelImportSettings::Unit::File, ModelImportSettings::Unit::Metres, ModelImportSettings::Unit::Centimetres,
            ModelImportSettings::Unit::Millimetres, ModelImportSettings::Unit::Inches, ModelImportSettings::Unit::Feet,
            ModelImportSettings::Unit::Custom };

        const char* UpName(ModelImportSettings::UpAxis up)
        {
            switch (up)
            {
            case ModelImportSettings::UpAxis::Y: return "Y is up";
            case ModelImportSettings::UpAxis::Z: return "Z is up (Blender, 3ds Max, CAD)";
            default:                             return "As the file says";
            }
        }

        std::string TextureSizeName(uint32_t size) { return size == 0 ? std::string("As in the file") : std::to_string(size) + " px"; }

        void Label(const char* text)
        {
            ImGui::TextColored(EditorTheme::Colors().textDim, "%s", text);
        }
    }

    void ModelImportSettingsEditor::Load(const std::string& modelPath)
    {
        m_Path = modelPath;
        m_Problems.clear();
        m_Error.clear();
        m_Saved = ModelImportSettings::LoadFor(modelPath, &m_Problems);
        m_Edit = m_Saved;
    }

    ModelImportSettingsEditor::Action ModelImportSettingsEditor::Draw(const std::string& modelPath, const ModelAsset* imported, bool busy)
    {
        if (modelPath != m_Path) Load(modelPath);
        const EditorTheme::Palette& c = EditorTheme::Colors();
        Action action = Action::None;

        ImGui::PushID("model_import_settings");
        if (!ImGui::CollapsingHeader("Import settings", ImGuiTreeNodeFlags_DefaultOpen))
        {
            ImGui::PopID();
            return action;
        }

        // ---- the size it comes in at: the quickest way to see a wrong unit
        if (imported)
        {
            DirectX::XMFLOAT3 lo, hi;
            Label("Size (width x height x depth)");
            if (imported->ComputeBounds(lo, hi))
                ImGui::TextUnformatted(ModelImporter::FormatSize(hi.x - lo.x, hi.y - lo.y, hi.z - lo.z).c_str());
            else
                ImGui::TextUnformatted("Nothing to measure");
            ImGui::Spacing();
        }

        const float width = -1.0f;
        Label("The file's numbers are in");
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo("##unit", DisplayName(m_Edit.unit)))
        {
            for (ModelImportSettings::Unit u : kUnits)
                if (ImGui::Selectable(DisplayName(u), m_Edit.unit == u)) m_Edit.unit = u;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The engine works in metres. 'As the file says' trusts the unit written in the file (FBX can say\n"
                              "centimetres; glTF is always metres). Choose the unit yourself when the model comes in 100 times\n"
                              "too big or too small.");
        if (m_Edit.unit == ModelImportSettings::Unit::Custom)
        {
            Label("Metres per unit");
            ImGui::SetNextItemWidth(width);
            float scale = m_Edit.customScale;
            if (ImGui::InputFloat("##scale", &scale, 0.0f, 0.0f, "%.6g") && scale > 0.0f) m_Edit.customScale = scale;
        }

        Label("Up axis");
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo("##up", UpName(m_Edit.up)))
        {
            for (ModelImportSettings::UpAxis up : { ModelImportSettings::UpAxis::File, ModelImportSettings::UpAxis::Y, ModelImportSettings::UpAxis::Z })
                if (ImGui::Selectable(UpName(up), m_Edit.up == up)) m_Edit.up = up;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("A model lying on its back was made with Z up: choose 'Z is up' to stand it up.");

        Label("Largest texture size");
        ImGui::SetNextItemWidth(width);
        if (ImGui::BeginCombo("##maxtex", TextureSizeName(m_Edit.maxTextureSize).c_str()))
        {
            for (uint32_t size : ModelImportSettings::kTextureSizes)
                if (ImGui::Selectable(TextureSizeName(size).c_str(), m_Edit.maxTextureSize == size)) m_Edit.maxTextureSize = size;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Larger textures are made smaller when the model is imported: less memory, faster to load, less sharp\n"
                              "up close. 4K textures take about 85 MB each; at 1024 px about 5 MB.");

        Label("Levels of detail");
        ImGui::SetNextItemWidth(width);
        int levels = static_cast<int>(m_Edit.lodLevels);
        if (ImGui::SliderInt("##lodlevels", &levels, 0, static_cast<int>(ModelImportSettings::kMaxLodLevels), levels == 0 ? "none" : "%d"))
            m_Edit.lodLevels = static_cast<uint32_t>(levels);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Coarser copies of each mesh, drawn when it is far away (fewer triangles, the same picture).\n"
                              "Small meshes get none. 0 = always the full mesh.");
        ImGui::BeginDisabled(m_Edit.lodLevels == 0);
        Label("Each level keeps");
        ImGui::SetNextItemWidth(width);
        float keep = m_Edit.lodReduction * 100.0f;
        if (ImGui::SliderFloat("##lodkeep", &keep, 10.0f, 90.0f, "%.0f %% of the triangles"))
            m_Edit.lodReduction = keep / 100.0f;
        ImGui::EndDisabled();
        ImGui::Checkbox("Use the file's own levels", &m_Edit.fileLods);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Objects called 'Rock_LOD0', 'Rock_LOD1' and so on are one rock, drawn coarser from afar.\n"
                              "Off: they are objects like any other, all seen at once.");
        ImGui::Checkbox("Keep the parts apart", &m_Edit.keepParts);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Usually small meshes with the same material are merged, which draws faster. On: every object of the file\n"
                              "stays one of its own, to be moved or deleted (a kit of walls, a set of plants).");

        Label("Colours painted on the vertices");
        ImGui::SetNextItemWidth(width);
        const auto colorsName = [](VertexColorUse use) { return use == VertexColorUse::On ? "Always" : use == VertexColorUse::Off ? "Never" : "Where they are meant as colour"; };
        if (ImGui::BeginCombo("##vertexcolors", colorsName(m_Edit.vertexColors)))
        {
            for (VertexColorUse use : { VertexColorUse::Auto, VertexColorUse::On, VertexColorUse::Off })
                if (ImGui::Selectable(colorsName(use), m_Edit.vertexColors == use)) m_Edit.vertexColors = use;
            ImGui::EndCombo();
        }
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("They tint the surface. In a glTF they always mean that; in other files they are used when there is no colour\n"
                              "picture, because many keep something else in them (how far leaves sway). Never: a model with odd stains.");

        ImGui::Checkbox("Lights", &m_Edit.lights);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The file's lamps come along with copies placed from now on. The strongest sun casts shadows, lamps do not until you say so.");
        ImGui::BeginDisabled(!m_Edit.lights);
        Label("Light strength");
        ImGui::SetNextItemWidth(width);
        float strength = m_Edit.lightStrength;
        if (ImGui::DragFloat("##lightstrength", &strength, 0.01f, 0.001f, 1000.0f, "%.3f x") && strength > 0.0f) m_Edit.lightStrength = strength;
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Every program counts light in its own way: when the lamps come in too bright or too dark, all of them at once.");
        ImGui::EndDisabled();
        ImGui::Checkbox("Fire and smoke", &m_Edit.effects);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("The file's particle emitters come along with copies placed from now on. A glTF has them as \"particles\" in the extras of an object.");
        ImGui::Checkbox("Collision shapes by name", &m_Edit.collision);
        if (ImGui::IsItemHovered())
            ImGui::SetTooltip("Objects called COL_..., UCX_... or ...-colonly are solid and not seen; ...-col is solid and seen.\n"
                              "Off: they are objects like any other.");

        for (const std::string& p : m_Problems)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
            ImGui::TextWrapped("%s: %s", ModelImportSettings::FileFor(m_Path).c_str(), p.c_str());
            ImGui::PopStyleColor();
        }
        if (!m_Error.empty())
        {
            ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
            ImGui::TextWrapped("%s", m_Error.c_str());
            ImGui::PopStyleColor();
        }

        ImGui::Spacing();
        ImGui::BeginDisabled(!HasChanges() || busy);
        const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
        if (ImGui::Button(imported ? "Apply and reimport" : "Apply", ImVec2(half, 0.0f)))
        {
            m_Error.clear();
            if (ModelImportSettings::SaveFor(m_Path, m_Edit, &m_Error))
            {
                m_Saved = m_Edit;
                m_Problems.clear();                         // the file is ours now
                if (imported) action = Action::Reimport;
            }
            else if (m_Error.empty())
                m_Error = "the settings could not be saved";
        }
        ImGui::SameLine();
        if (ImGui::Button("Revert", ImVec2(half, 0.0f))) m_Edit = m_Saved;
        ImGui::EndDisabled();
        if (!imported)
            ImGui::TextColored(c.textDim, "Used when the model is imported.");
        else if (m_Edit.unit != m_Saved.unit || m_Edit.customScale != m_Saved.customScale || m_Edit.up != m_Saved.up)
        {
            ImGui::PushStyleColor(ImGuiCol_Text, c.textDim);
            ImGui::TextWrapped("Copies already in the scene get the new meshes and textures but keep their size and turn; copies added from now on use the new unit and up axis.");
            ImGui::PopStyleColor();
        }

        if (imported && (m_Edit.fileLods != m_Saved.fileLods || m_Edit.keepParts != m_Saved.keepParts))
        {
            ImGui::PushStyleColor(ImGuiCol_Text, c.warning);
            ImGui::TextWrapped("The model will consist of other parts. Copies already in a scene know theirs by number and will show the wrong ones: place them anew.");
            ImGui::PopStyleColor();
        }

        ImGui::PopID();
        return action;
    }
}
