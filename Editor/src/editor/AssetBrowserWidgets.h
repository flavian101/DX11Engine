#pragma once
#include "EditorIcons.h"
#include "assets/AssetIndex.h"
#include "imgui.h"
#include <string>

namespace DXEngine::BrowserUi
{
    // ==================================================================
    // The drawing of the Content Browser, apart from what it is about: tiles, list rows, filter chips, thumbnails. Only ImGui,
    // the icons and the theme: nothing here knows about the scene, the importer or the GPU.
    // ==================================================================
    ImVec4 KindColor(Assets::AssetKind kind);
    Icon   KindIcon(Assets::AssetKind kind);
    ImVec4 StarColor();
    ImU32  Tint(const ImVec4& color, float alphaScale = 1.0f);

    // 'text' cut to 'maxWidth' pixels, with "..." where it was cut.
    std::string FitText(const std::string& text, float maxWidth);

    // A picture drawn as large as fits in [min, max] with its aspect kept (a "contain" fit), centred.
    void DrawContained(ImDrawList* list, ImTextureID texture, ImVec2 min, ImVec2 max, int width, int height, float rounding);

    // What a tile or a row shows. Filled by the panel, drawn here.
    struct ItemVisual
    {
        std::string title;
        std::string caption;                 // grid: second line ("Texture - Normal"); list: the type column
        std::string detail;                  // list: the size column
        Assets::AssetKind kind = Assets::AssetKind::Other;
        bool        isFolder = false;
        ImTextureID thumb = 0;               // 0 = none: the kind's icon is drawn instead
        int         thumbWidth = 0, thumbHeight = 0;
        bool        loading = false;         // a thumbnail is on its way (the icon pulses)
        bool        failed = false;          // the picture could not be read (a warning mark)
        bool        selected = false;
        bool        badgeCheck = false;      // a model that is imported
        bool        dimmed = false;          // not available (drawn faded)
        bool        missing = false;         // the file is not there (drawn in red)
        bool        canStar = false;         // it can be a favourite: a star to press while the mouse is over it
        bool        starred = false;         // it is one: the star is always there
    };

    struct ItemResult
    {
        bool hovered = false;
        bool clicked = false;                // pressed
        bool doubleClicked = false;
        bool star = false;                   // its star was pressed (and nothing else)
    };

    // The caller has done PushID. The tile is the LAST ITEM afterwards: BeginPopupContextItem / BeginDragDropSource work on it.
    ItemResult DrawTile(const ItemVisual& item, float tileSize);
    float TileHeight(float tileSize);        // what DrawTile takes: the picture's square and the two text lines
    // A full-width row (the list view).
    ItemResult DrawRow(const ItemVisual& item, float width);
    float RowHeight();

    // A filter pill: "Models  12". True when clicked.
    bool DrawChip(const char* id, const char* label, int count, bool active);

    // ---- the window around the tiles
    std::string IconPad(const char* label);                                                           // ... with room for an icon in front of it
    void DrawIconBeside(ImVec2 itemMin, float itemHeight, Icon icon, const ImVec4& color, float xOffset);      // ... and the icon
    bool IconTextButton(const char* id, Icon icon, const char* label, bool primary = false);          // a button with an icon in front of its label
    bool SelectableWithIcon(const char* label, Icon icon, const ImVec4& color, bool selected);
    // A thin draggable bar between two panes. 'size' is in logical pixels; 'sign' +1: dragging right makes it larger (a pane on its left).
    void Splitter(const char* id, float* size, float minSize, float maxSize, float height, float sign);
    bool BeginPane(const char* id, ImVec2 size, float alpha);                                         // ImGui::EndChild ends it, whatever it says
    void Field(const char* label, const std::string& value);                                          // a small heading and what there is to say
    void CenteredText(const char* text, const ImVec4& color);

    // ---- names
    std::string Title(const Assets::AssetEntry& entry);                                               // "rock_normal"
    std::string Caption(const Assets::AssetEntry& entry);                                             // "Texture - Normal", "Skybox - cube map", "Model", "TXT file"
}
