#include "dxpch.h"
#include "FieldRows.h"
#include "EntityField.h"
#include "InputFields.h"
#include "LayerField.h"
#include "editor/AssetPicker.h"
#include "editor/EditorContext.h"
#include "editor/PropertyGrid.h"
#include <algorithm>
#include <stdexcept>

#include "imgui.h"

namespace DXEngine
{
    namespace
    {
        bool FileRow(const char* label, std::string& path, FieldFile file, const char* tooltip, const char* none)
        {
            AssetPicker::Options o;
            switch (file)
            {
            case FieldFile::Scene:   o.kind = AssetPicker::Kind::Scene;   o.importFolder = "scenes";   break;
            case FieldFile::Picture: o.kind = AssetPicker::Kind::Texture; o.importFolder = "textures"; break;
            case FieldFile::Font:    o.kind = AssetPicker::Kind::Font;    o.importFolder = "fonts";    break;
            case FieldFile::Sound:   o.kind = AssetPicker::Kind::Sound;   o.importFolder = "sounds";   break;
            case FieldFile::Any:                                                                       // (there is no list of everything)
                PropertyGrid::Label(label, tooltip);
                return InputFields::Text("##v", path);
            }
            o.tooltip = tooltip;
            if (none) o.emptyText = none;
            return AssetPicker::Row(label, path, o);
        }

        // by a pixel, where the description says nothing about it: no more than a two hundredth of the way
        double StepOf(const ComponentField& f)
        {
            if (f.step > 0.0) return f.step;
            if (f.kind == FieldKind::Whole) return 0.2;
            return f.Limited() ? std::min(0.05, (f.highest - f.lowest) / 200.0) : 0.05;
        }
    }

    FieldRows::FieldRows(EditorContext& ctx, Entity entity, const ComponentDescription& of, void* component)
        : m_Ctx(ctx), m_Entity(entity), m_Of(of), m_Component(component), m_Taken(of.fields.size(), false) {}

    const ComponentField& FieldRows::Take(const char* key)
    {
        const ComponentField* field = m_Of.Find(key);
        if (!field) throw std::logic_error("FieldRows: '" + m_Of.name + "' has no setting '" + key + "'");
        m_Taken[static_cast<size_t>(field - m_Of.fields.data())] = true;
        return *field;
    }

    bool FieldRows::Row(const char* key, const RowAs& as)
    {
        const ComponentField& field = Take(key);
        return !m_Closed && Draw(field, as);
    }

    bool FieldRows::RowIf(bool shown, const char* key, const RowAs& as)
    {
        const ComponentField& field = Take(key);
        return shown && !m_Closed && Draw(field, as);
    }

    void FieldRows::Leave(std::initializer_list<const char*> keys) { for (const char* key : keys) Take(key); }

    bool FieldRows::BeginGroup(const char* label, bool defaultOpen)
    {
        m_Closed = !PropertyGrid::Section(label, defaultOpen);
        if (!m_Closed) PropertyGrid::Begin(label);
        return !m_Closed;
    }

    void FieldRows::EndGroup()
    {
        if (!m_Closed) PropertyGrid::End();
        m_Closed = false;
    }

    bool FieldRows::Rest()
    {
        if (std::find(m_Taken.begin(), m_Taken.end(), false) == m_Taken.end()) return false;
        bool changed = false;
        PropertyGrid::Begin("the rest");
        for (size_t i = 0; i < m_Taken.size(); ++i)
        {
            if (m_Taken[i]) continue;
            m_Taken[i] = true;
            changed |= Draw(m_Of.fields[i], {});
        }
        PropertyGrid::End();
        return changed;
    }

    bool FieldRows::Draw(const ComponentField& f, const RowAs& as)
    {
        const char* label = as.name ? as.name : f.name.c_str();
        const char* hint = as.hint ? as.hint : f.hint.empty() ? nullptr : f.hint.c_str();
        const char* format = as.format ? as.format : !f.format.empty() ? f.format.c_str() : f.kind == FieldKind::Whole ? "%.0f" : "%.2f";
        const float step = static_cast<float>(StepOf(f));
        // what this row may set: the setting's own limits, or closer ones
        double lowest = as.lowest.value_or(f.lowest), highest = as.highest.value_or(f.highest);
        if (f.Limited()) { lowest = std::max(lowest, f.lowest); highest = std::min(highest, f.highest); }
        void* at = f.In(m_Component);

        switch (f.kind)
        {
        case FieldKind::Number:
        {
            float v = static_cast<float>(f.Get(m_Component));
            const bool changed = f.usualLowest != f.usualHighest
                ? PropertyGrid::Slider(label, v, static_cast<float>(highest != lowest ? std::max(f.usualLowest, lowest) : f.usualLowest), static_cast<float>(highest != lowest ? std::min(f.usualHighest, highest) : f.usualHighest), format, hint)
                : PropertyGrid::Float(label, v, step, static_cast<float>(lowest), static_cast<float>(highest), format, hint);
            // (a number that is typed can be any)
            if (changed) f.Set(m_Component, lowest < highest ? std::clamp<double>(v, lowest, highest) : v);
            return changed;
        }
        case FieldKind::Whole:
        {
            double v = f.Get(m_Component);
            PropertyGrid::Label(label, hint);
            ImGui::PushID(label);
            const bool changed = ImGui::DragScalar("##v", ImGuiDataType_Double, &v, step, &lowest, &highest, format, ImGuiSliderFlags_AlwaysClamp);
            ImGui::PopID();
            if (changed) f.Set(m_Component, v);
            return changed;
        }
        case FieldKind::YesNo: return PropertyGrid::Checkbox(label, *static_cast<bool*>(at), hint);
        case FieldKind::Choice:
        {
            std::vector<const char*> names;
            int index = 0;
            for (size_t i = 0; i < f.choices.size(); ++i)
            {
                names.push_back(f.choices[i].name.c_str());
                if (f.choices[i].value == static_cast<int>(f.Get(m_Component))) index = static_cast<int>(i);
            }
            if (!PropertyGrid::Combo(label, index, names.data(), static_cast<int>(names.size()), hint)) return false;
            f.Set(m_Component, f.choices[static_cast<size_t>(index)].value);
            m_Ctx.MarkEdited();
            return true;
        }
        case FieldKind::Vector:
        {
            float* v = static_cast<float*>(at);
            bool changed = false;
            if (f.count == 3)
                changed = PropertyGrid::Vec3(label, *static_cast<DirectX::XMFLOAT3*>(at), step, *static_cast<const DirectX::XMFLOAT3*>(f.In(m_Of.usual.get())), format, hint);
            else
                changed = PropertyGrid::Floats(label, v, f.count, step, static_cast<float>(lowest), static_cast<float>(highest), format, hint);
            for (int i = 0; changed && f.Limited() && i < f.count; ++i) v[i] = std::clamp(v[i], static_cast<float>(lowest), static_cast<float>(highest));
            return changed;
        }
        case FieldKind::Colour: return f.count == 4 ? PropertyGrid::Color4(label, static_cast<float*>(at), hint) : PropertyGrid::Color3(label, static_cast<float*>(at), false, hint);
        case FieldKind::Text:
        {
            PropertyGrid::Label(label, hint);
            ImGui::PushID(label);
            const bool changed = InputFields::Text("##v", *static_cast<std::string*>(at));
            ImGui::PopID();
            return changed;
        }
        case FieldKind::Layer:  return LayerField::One(m_Ctx, label, *static_cast<std::string*>(at), as.usualLayer ? as.usualLayer : f.usualLayer, hint);
        case FieldKind::Layers: return LayerField::Several(m_Ctx, label, *static_cast<std::vector<std::string>*>(at), as.none ? as.none : "All", hint);
        case FieldKind::File:
        {
            ImGui::PushID(label);
            const bool changed = FileRow(label, *static_cast<std::string*>(at), f.file, hint, as.none);
            ImGui::PopID();
            if (changed) m_Ctx.MarkEdited();
            return changed;
        }
        case FieldKind::Entity:
        {
            if (!m_Ctx.scene) return false;
            const bool trigger = f.to == LinkTo::Trigger;
            const char* none = as.none ? as.none : f.orItsOwn ? (trigger ? "Its own Trigger" : "Its own") : trigger ? "Nothing" : "None";
            ImGui::PushID(label);
            const bool changed = EntityField::Draw(m_Ctx, label, *static_cast<Uuid*>(at), f.to, hint, none, f.to == LinkTo::Path ? m_Entity : Entity());
            ImGui::PopID();
            return changed;
        }
        case FieldKind::Own:
        {
            // (only its section knows how to change it: here is what the scene file says)
            Json::Value all = Json::Value::MakeObject();
            f.save(m_Component, all);
            PropertyGrid::Label(label, hint);
            ImGui::TextDisabled("%s", all.Has(f.key) ? all[f.key].Dump(0).c_str() : "-");
            return false;
        }
        }
        return false;
    }
}
