#include "AssetBrowserWidgets.h"
#include "EditorTheme.h"
#include "resources/texture/TextureNaming.h"
#include <algorithm>
#include <cmath>

namespace DXEngine::BrowserUi
{
    using Assets::AssetKind;

    ImVec4 KindColor(AssetKind kind)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        switch (kind)
        {
        case AssetKind::Model:   return c.kindMesh;
        case AssetKind::Texture: return c.kindTexture;
        case AssetKind::Skybox:  return c.kindSky;
        case AssetKind::Scene:   return c.kindScene;
        case AssetKind::Prefab:  return c.accent;
        case AssetKind::Material: return c.kindParticles;
        case AssetKind::MaterialGraph: return c.kindShader;
        case AssetKind::Shader:  return c.kindShader;
        case AssetKind::Font:    return c.kindScreen;
        case AssetKind::Sound:   return c.kindSound;
        case AssetKind::Other:   return c.kindEmpty;
        }
        return c.kindEmpty;
    }

    Icon KindIcon(AssetKind kind)
    {
        switch (kind)
        {
        case AssetKind::Model:   return Icon::Mesh;
        case AssetKind::Texture: return Icon::Image;
        case AssetKind::Skybox:  return Icon::Sky;
        case AssetKind::Scene:   return Icon::SceneFile;
        case AssetKind::Prefab:  return Icon::Prefab;
        case AssetKind::Material: return Icon::Material;
        case AssetKind::MaterialGraph: return Icon::States;
        case AssetKind::Shader:  return Icon::Code;
        case AssetKind::Font:    return Icon::Letters;
        case AssetKind::Sound:   return Icon::Sound;
        case AssetKind::Other:   return Icon::File;
        }
        return Icon::File;
    }

    ImU32 Tint(const ImVec4& color, float alphaScale)
    {
        return ImGui::ColorConvertFloat4ToU32(ImVec4(color.x, color.y, color.z, color.w * alphaScale));
    }

    std::string FitText(const std::string& text, float maxWidth)
    {
        if (text.empty() || ImGui::CalcTextSize(text.c_str()).x <= maxWidth) return text;
        const float dots = ImGui::CalcTextSize("...").x;
        if (maxWidth <= dots) return std::string();

        // the longest prefix that still leaves room for the dots (binary search over the byte count; never cuts a UTF-8 sequence)
        size_t lo = 0, hi = text.size();
        while (lo < hi)
        {
            const size_t mid = (lo + hi + 1) / 2;
            size_t cut = mid;
            while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
            const std::string head = text.substr(0, cut);
            if (ImGui::CalcTextSize(head.c_str()).x + dots <= maxWidth) lo = mid; else hi = mid - 1;
        }
        size_t cut = lo;
        while (cut > 0 && cut < text.size() && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
        return text.substr(0, cut) + "...";
    }

    void DrawContained(ImDrawList* list, ImTextureID texture, ImVec2 min, ImVec2 max, int width, int height, float rounding)
    {
        const float boxW = max.x - min.x, boxH = max.y - min.y;
        float w = boxW, h = boxH;
        if (width > 0 && height > 0)
        {
            const float aspect = static_cast<float>(width) / static_cast<float>(height);
            if (aspect >= boxW / boxH) h = boxW / aspect; else w = boxH * aspect;
        }
        const ImVec2 a(min.x + (boxW - w) * 0.5f, min.y + (boxH - h) * 0.5f);
        list->AddImageRounded(ImTextureRef(texture), a, ImVec2(a.x + w, a.y + h), ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, rounding);
    }

    namespace
    {
        void DrawKindIcon(ImDrawList* list, const ItemVisual& item, ImVec2 center, float size)
        {
            const EditorTheme::Palette& c = EditorTheme::Colors();
            float alpha = item.dimmed ? 0.35f : 0.75f;
            if (item.loading) alpha *= 0.55f + 0.45f * (0.5f + 0.5f * std::sin(static_cast<float>(ImGui::GetTime()) * 4.0f));
            const ImVec4 color = item.isFolder ? c.kindFolder : KindColor(item.kind);
            EditorIcons::Draw(list, item.isFolder ? Icon::Folder : KindIcon(item.kind), center, size, Tint(color, alpha));
        }

        void DrawBadge(ImDrawList* list, ImVec2 center, float radius, const ImVec4& fill, Icon icon, ImU32 iconColor)
        {
            list->AddCircleFilled(center, radius, Tint(fill));
            EditorIcons::Draw(list, icon, center, radius * 1.25f, iconColor);
        }

        // The star of a tile or row that has just been drawn. A press on it is about nothing else.
        void DrawStar(ImDrawList* list, const ItemVisual& item, ItemResult& result, ImVec2 center, float radius, bool plate)
        {
            if (!item.canStar || (!item.starred && !result.hovered)) return;
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const bool over = result.hovered && std::fabs(mouse.x - center.x) <= radius * 1.2f && std::fabs(mouse.y - center.y) <= radius * 1.2f;
            if (plate) list->AddCircleFilled(center, radius, IM_COL32(12, 13, 16, over ? 230 : 170));
            EditorIcons::Draw(list, item.starred ? Icon::Star : Icon::StarOutline, center, radius * (over ? 1.6f : 1.35f), Tint(item.starred || over ? StarColor() : ImVec4(1, 1, 1, 0.8f)));
            if (!over) return;
            result.star = result.clicked;
            result.clicked = result.doubleClicked = false;
        }
    }

    ImVec4 StarColor() { return ImVec4(1.0f, 0.79f, 0.28f, 1.0f); }

    float TileHeight(float tileSize)
    {
        return tileSize + ImGui::GetTextLineHeight() * 2.0f + 8.0f * EditorTheme::Scale();
    }

    ItemResult DrawTile(const ItemVisual& item, float tileSize)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        ImDrawList* list = ImGui::GetWindowDrawList();

        const float pad = 6.0f * scale;
        const float lineH = ImGui::GetTextLineHeight();
        const float labelH = lineH * 2.0f + 8.0f * scale;
        const ImVec2 size(tileSize, tileSize + labelH);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + size.x, min.y + size.y);

        ImGui::InvisibleButton("##tile", size);
        ItemResult result;
        result.hovered = ImGui::IsItemHovered();
        result.clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        result.doubleClicked = result.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

        // the card
        const float rounding = 7.0f * scale;
        if (item.selected)
        {
            list->AddRectFilled(min, max, Tint(c.accentSoft, 0.55f), rounding);
            list->AddRect(min, max, Tint(c.accent, 0.95f), rounding, 0, 1.5f * scale);
        }
        else
            list->AddRectFilled(min, max, item.missing ? Tint(c.danger, result.hovered ? 0.24f : 0.14f) : IM_COL32(255, 255, 255, result.hovered ? 22 : 8), rounding);

        // the picture (or the kind's icon on a dark plate)
        const ImVec2 imgMin(min.x + pad, min.y + pad);
        const ImVec2 imgMax(max.x - pad, min.y + tileSize - pad);
        const float plateRounding = 4.0f * scale;
        if (!item.isFolder)
            list->AddRectFilled(imgMin, imgMax, IM_COL32(22, 24, 29, 255), plateRounding);

        if (item.thumb != 0)
        {
            DrawContained(list, item.thumb, imgMin, imgMax, item.thumbWidth, item.thumbHeight, plateRounding);
        }
        else
        {
            const ImVec2 center((imgMin.x + imgMax.x) * 0.5f, (imgMin.y + imgMax.y) * 0.5f);
            DrawKindIcon(list, item, center, (imgMax.x - imgMin.x) * (item.isFolder ? 0.62f : 0.46f));
        }

        // the kind's colour along the bottom of the picture, as Unreal does
        if (!item.isFolder)
            list->AddRectFilled(ImVec2(imgMin.x, imgMax.y - 3.0f * scale), imgMax, Tint(KindColor(item.kind), item.dimmed ? 0.4f : 0.95f),
                                plateRounding, ImDrawFlags_RoundCornersBottom);

        // badges
        const float badge = 8.5f * scale;
        if (!item.isFolder && tileSize >= 84.0f * scale)
        {
            const ImVec2 at(imgMin.x + badge + 3.0f * scale, imgMin.y + badge + 3.0f * scale);
            list->AddCircleFilled(at, badge, IM_COL32(12, 13, 16, 170));
            EditorIcons::Draw(list, KindIcon(item.kind), at, badge * 1.25f, Tint(KindColor(item.kind)));
        }
        if (item.missing)
            DrawBadge(list, ImVec2(imgMax.x - badge - 3.0f * scale, imgMin.y + badge + 3.0f * scale), badge, c.danger, Icon::Close, IM_COL32(40, 8, 8, 255));
        else if (item.badgeCheck)
            DrawBadge(list, ImVec2(imgMax.x - badge - 3.0f * scale, imgMin.y + badge + 3.0f * scale), badge, c.success, Icon::Check, IM_COL32(12, 24, 16, 255));
        else if (item.failed)
            DrawBadge(list, ImVec2(imgMax.x - badge - 3.0f * scale, imgMin.y + badge + 3.0f * scale), badge, c.warning, Icon::Warning, IM_COL32(40, 28, 6, 255));

        DrawStar(list, item, result, ImVec2(imgMax.x - badge - 3.0f * scale, imgMax.y - badge - 6.0f * scale), badge, true);

        // the two lines under it
        const float textW = tileSize - 2.0f * pad;
        const float textY = imgMax.y + 5.0f * scale;
        list->AddText(ImVec2(min.x + pad, textY), Tint(c.text, item.dimmed ? 0.5f : 1.0f), FitText(item.title, textW).c_str());
        if (!item.caption.empty())
            list->AddText(ImVec2(min.x + pad, textY + lineH), Tint(item.missing ? c.danger : c.textDim), FitText(item.caption, textW).c_str());

        return result;
    }

    float RowHeight()
    {
        return std::max(ImGui::GetFrameHeight(), 28.0f * EditorTheme::Scale());
    }

    ItemResult DrawRow(const ItemVisual& item, float width)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        ImDrawList* list = ImGui::GetWindowDrawList();

        const float height = RowHeight();
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + width, min.y + height);
        ImGui::InvisibleButton("##row", ImVec2(width, height));

        ItemResult result;
        result.hovered = ImGui::IsItemHovered();
        result.clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
        result.doubleClicked = result.hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left);

        if (item.selected) list->AddRectFilled(min, max, Tint(c.accentSoft, 0.55f), 4.0f * scale);
        else if (item.missing) list->AddRectFilled(min, max, Tint(c.danger, result.hovered ? 0.24f : 0.14f), 4.0f * scale);
        else if (result.hovered) list->AddRectFilled(min, max, IM_COL32(255, 255, 255, 18), 4.0f * scale);

        const float thumb = height - 6.0f * scale;
        const ImVec2 tMin(min.x + 6.0f * scale, min.y + 3.0f * scale);
        const ImVec2 tMax(tMin.x + thumb, tMin.y + thumb);
        if (item.thumb != 0)
            DrawContained(list, item.thumb, tMin, tMax, item.thumbWidth, item.thumbHeight, 3.0f * scale);
        else
            DrawKindIcon(list, item, ImVec2((tMin.x + tMax.x) * 0.5f, (tMin.y + tMax.y) * 0.5f), thumb * 0.85f);

        const float textY = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
        const float nameX = tMax.x + 10.0f * scale;
        const float typeX = min.x + width * 0.58f;
        const float sizeRight = max.x - 12.0f * scale;
        list->AddText(ImVec2(nameX, textY), Tint(c.text, item.dimmed ? 0.5f : 1.0f), FitText(item.title, typeX - nameX - 46.0f * scale).c_str());
        if (!item.caption.empty())
            list->AddText(ImVec2(typeX, textY), Tint(item.missing ? c.danger : c.textDim), FitText(item.caption, sizeRight - typeX - 70.0f * scale).c_str());
        if (!item.detail.empty())
        {
            const float w = ImGui::CalcTextSize(item.detail.c_str()).x;
            list->AddText(ImVec2(sizeRight - w, textY), Tint(c.textDim), item.detail.c_str());
        }
        if (item.badgeCheck)
            EditorIcons::Draw(list, Icon::Check, ImVec2(typeX - 14.0f * scale, min.y + height * 0.5f), 12.0f * scale, Tint(c.success));
        DrawStar(list, item, result, ImVec2(typeX - 33.0f * scale, min.y + height * 0.5f), 8.5f * scale, false);
        return result;
    }

    bool DrawChip(const char* id, const char* label, int count, bool active)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        ImDrawList* list = ImGui::GetWindowDrawList();

        const std::string number = count >= 0 ? std::to_string(count) : std::string();
        const float labelW = ImGui::CalcTextSize(label).x;
        const float numberW = number.empty() ? 0.0f : ImGui::CalcTextSize(number.c_str()).x + 6.0f * scale;
        const float height = ImGui::GetFrameHeight() * 0.86f;
        const ImVec2 size(labelW + numberW + 22.0f * scale, height);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const ImVec2 max(min.x + size.x, min.y + size.y);

        ImGui::PushID(id);
        const bool clicked = ImGui::InvisibleButton("##chip", size);
        const bool hovered = ImGui::IsItemHovered();
        ImGui::PopID();

        const float r = height * 0.5f;
        if (active) list->AddRectFilled(min, max, Tint(c.accent, 0.92f), r);
        else
        {
            list->AddRectFilled(min, max, IM_COL32(255, 255, 255, hovered ? 26 : 12), r);
            list->AddRect(min, max, IM_COL32(255, 255, 255, 22), r);
        }
        const float y = min.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
        list->AddText(ImVec2(min.x + 11.0f * scale, y), active ? IM_COL32(255, 255, 255, 255) : Tint(c.text), label);
        if (!number.empty())
            list->AddText(ImVec2(min.x + 11.0f * scale + labelW + 6.0f * scale, y), active ? IM_COL32(255, 255, 255, 190) : Tint(c.textDim), number.c_str());
        return clicked;
    }

    // ---------------------------------------------------------------- the window around the tiles
    // A button / selectable with a vector icon in front of its label (the icon is drawn over a few leading spaces).
    std::string IconPad(const char* label)
    {
        const float iconW = 18.0f * EditorTheme::Scale();
        const float spaceW = std::max(1.0f, ImGui::CalcTextSize(" ").x);
        return std::string(static_cast<size_t>(std::ceil(iconW / spaceW)), ' ') + label;
    }

    void DrawIconBeside(ImVec2 itemMin, float itemHeight, Icon icon, const ImVec4& color, float xOffset)
    {
        const float size = 14.0f * EditorTheme::Scale();
        EditorIcons::Draw(ImGui::GetWindowDrawList(), icon, ImVec2(itemMin.x + xOffset + size * 0.5f, itemMin.y + itemHeight * 0.5f), size, Tint(color));
    }

    bool IconTextButton(const char* id, Icon icon, const char* label, bool primary)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const std::string text = IconPad(label) + "##" + id;
        if (primary) ImGui::PushStyleColor(ImGuiCol_Button, c.accent);
        const bool clicked = ImGui::Button(text.c_str());
        if (primary) ImGui::PopStyleColor();
        DrawIconBeside(start, ImGui::GetItemRectSize().y, icon, primary ? ImVec4(1, 1, 1, 1) : c.text, ImGui::GetStyle().FramePadding.x);
        return clicked;
    }

    bool SelectableWithIcon(const char* label, Icon icon, const ImVec4& color, bool selected)
    {
        const ImVec2 start = ImGui::GetCursorScreenPos();
        const std::string text = IconPad(label);
        const bool clicked = ImGui::Selectable(text.c_str(), selected);
        DrawIconBeside(start, ImGui::GetItemRectSize().y, icon, color, 2.0f * EditorTheme::Scale());
        return clicked;
    }

    // A thin draggable bar between two panes. 'size' is in logical pixels; 'sign' +1: dragging right makes it larger (a pane on its left).
    void Splitter(const char* id, float* size, float minSize, float maxSize, float height, float sign)
    {
        const float scale = EditorTheme::Scale();
        const ImVec2 min = ImGui::GetCursorScreenPos();
        const float thick = 6.0f * scale;
        ImGui::InvisibleButton(id, ImVec2(thick, height));
        const bool active = ImGui::IsItemActive();
        const bool hovered = ImGui::IsItemHovered();
        if (hovered || active) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
        if (active) *size = std::clamp(*size + sign * ImGui::GetIO().MouseDelta.x / scale, minSize, maxSize);

        const ImU32 color = active ? Tint(EditorTheme::Colors().accent) : IM_COL32(255, 255, 255, hovered ? 90 : 20);
        ImGui::GetWindowDrawList()->AddRectFilled(ImVec2(min.x + thick * 0.5f - 1.0f, min.y + 4.0f * scale),
                                                  ImVec2(min.x + thick * 0.5f + 1.0f, min.y + height - 4.0f * scale), color, 1.0f);
    }

    bool BeginPane(const char* id, ImVec2 size, float alpha)
    {
        ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, alpha));
        ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 6.0f * EditorTheme::Scale());
        const bool visible = ImGui::BeginChild(id, size, ImGuiChildFlags_AlwaysUseWindowPadding);
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();
        return visible;
    }

    void Field(const char* label, const std::string& value)
    {
        ImGui::TextColored(EditorTheme::Colors().textDim, "%s", label);
        ImGui::TextWrapped("%s", value.c_str());
        ImGui::Spacing();
    }

    void CenteredText(const char* text, const ImVec4& color)
    {
        const ImVec2 size = ImGui::CalcTextSize(text, nullptr, false, ImGui::GetContentRegionAvail().x - 20.0f);
        ImGui::SetCursorPosX(std::max(0.0f, (ImGui::GetContentRegionAvail().x - size.x) * 0.5f + ImGui::GetCursorPosX()));
        ImGui::PushStyleColor(ImGuiCol_Text, color);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + size.x + 2.0f);
        ImGui::TextUnformatted(text);
        ImGui::PopTextWrapPos();
        ImGui::PopStyleColor();
    }

    // ---------------------------------------------------------------- names
    static const char* TextureTypeName(TextureType type)
    {
        switch (type)
        {
        case TextureType::Diffuse:          return "Albedo";
        case TextureType::Normal:           return "Normal";
        case TextureType::Specular:         return "Specular";
        case TextureType::Roughness:        return "Roughness";
        case TextureType::Metallic:         return "Metallic";
        case TextureType::AmbientOcclusion: return "Ambient occlusion";
        case TextureType::Height:           return "Height";
        case TextureType::Emissive:         return "Emissive";
        case TextureType::Opacity:          return "Opacity";
        default:                            return nullptr;
        }
    }

    // "Texture - Normal", "Skybox - cube map", "Model", "TXT file": the second line of a tile
    std::string Caption(const Assets::AssetEntry& e)
    {
        switch (e.kind)
        {
        case AssetKind::Model:   return "Model";
        case AssetKind::Scene:   return "Scene";
        case AssetKind::Prefab:  return "Prefab";
        case AssetKind::Material: return "Material";
        case AssetKind::MaterialGraph: return "Material graph";
        case AssetKind::Font:    return "Font";
        case AssetKind::Sound:   return "Sound";
        case AssetKind::Shader:  return "Shader";
        case AssetKind::Skybox:  return e.isCubeMap ? "Skybox - cube map" : "Skybox - HDRI";
        case AssetKind::Texture:
        {
            const char* type = TextureTypeName(TextureUtils::DetectTextureType(e.name));
            return type ? std::string("Texture - ") + type : std::string("Texture");
        }
        case AssetKind::Other:
        {
            std::string ext = e.extension.empty() ? std::string() : e.extension.substr(1);
            for (char& c : ext) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            return ext.empty() ? "File" : ext + " file";
        }
        }
        return "File";
    }

    std::string Title(const Assets::AssetEntry& e)
    {
        return (e.kind == AssetKind::Shader || e.kind == AssetKind::Other) ? e.name : e.Stem();
    }
}
