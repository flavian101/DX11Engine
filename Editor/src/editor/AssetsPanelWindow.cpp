// AssetsPanel, the window: the bar above, the sources and folders on the left, the tiles, and the strip with the log below.
#include "dxpch.h"
#include "AssetsPanel.h"
#include "AssetBrowserWidgets.h"
#include "EditorContext.h"
#include "EditorIcons.h"
#include "EditorTheme.h"
#include "MaterialTools.h"
#include "PathPayload.h"
#include "PlatformDialogs.h"
#include "PrefabTools.h"
#include "PropertyGrid.h"
#include "assets/AssetNames.h"
#include "assets/FileOps.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <filesystem>

namespace fs = std::filesystem;

namespace DXEngine
{
    using namespace BrowserUi;
    using Assets::AssetEntry;
    using Assets::AssetKind;
    using FileOps::ToPath;
    using FileOps::Utf8;

    // ============================================================================ the window
    void AssetsPanel::OnImGui(EditorContext& ctx, bool* open)
    {
        m_Visible = m_HasKeyboard = false;
        if (open && !*open) return;
        const float scale = EditorTheme::Scale();
        ImGui::SetNextWindowSize(ImVec2(1100.0f * scale, 340.0f * scale), ImGuiCond_FirstUseEver);
        if (m_FocusRequested) { ImGui::SetNextWindowFocus(); m_FocusRequested = false; }
        if (!ImGui::Begin(kWindowTitle, open)) { ImGui::End(); return; }

        m_Visible = true;
        if (!m_Scanned || m_RescanPending) { Rescan(); m_RescanPending = false; }
        RefreshItems(ctx);

        DrawToolbar(ctx);
        DrawChips(ctx);

        const ImGuiStyle& style = ImGui::GetStyle();
        const float footer = ImGui::GetFrameHeight() + 6.0f * scale;
        const float drawer = m_LogOpen ? 150.0f * scale + style.ItemSpacing.y : 0.0f;
        const float body = std::max(60.0f * scale, ImGui::GetContentRegionAvail().y - footer - drawer - style.ItemSpacing.y);
        DrawBody(ctx, body);

        if (m_LogOpen) DrawLogDrawer();
        DrawFooter(ctx);
        // The keys of the selected file or folder, while the keyboard is in this window and not in a field of it.
        m_HasKeyboard = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
        if (m_HasKeyboard && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
        {
            if (ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A, false)) SelectAll();
            if (ImGui::IsKeyPressed(ImGuiKey_F2, false) || ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                size_t others = 0;
                AssetFileTools::Targets targets;
                if (ShowsSelected()) targets = SelectedTargets(ctx, &others);
                ctx.files.HandleKeys(ctx, targets, others);
            }
        }
        ImGui::End();
    }

    void AssetsPanel::DrawToolbar(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImGuiStyle& style = ImGui::GetStyle();
        const float frame = ImGui::GetFrameHeight();
        const bool searching = m_Filter[0] != '\0';

        // ---- left: back, forward, rescan, import
        ImGui::BeginDisabled(m_Back.empty() && m_View == View::Folders);
        if (EditorIcons::Button("##back", Icon::ChevronLeft, false, "Back"))
        {
            if (m_View != View::Folders) Show(View::Folders);    // back to the folder it was opened from
            else {
            const std::string target = m_Back.back();
            m_Back.pop_back();
            m_Forward.push_back(m_Current);
            NavigateTo(target, false);
            }
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(m_Forward.empty());
        if (EditorIcons::Button("##forward", Icon::ChevronRight, false, "Forward"))
        {
            const std::string target = m_Forward.back();
            m_Forward.pop_back();
            m_Back.push_back(m_Current);
            NavigateTo(target, false);
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (EditorIcons::Button("##rescan", Icon::Refresh, false, "Read the assets folder again")) m_RescanPending = true;
        ImGui::SameLine();

        if (IconTextButton("newMaterial", Icon::Material, "Material")) ShowMade(ctx, MaterialTools::MakeNew(ctx, m_View == View::Folders ? StoredFolder(ctx, m_Current) : std::string()));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("A new material file, for many objects");
        ImGui::SameLine();
        if (IconTextButton("import", Icon::Download, "Import", true)) ImGui::OpenPopup("##importMenu");
        if (ImGui::BeginPopup("##importMenu"))
        {
            if (ImGui::MenuItem("Models...")) m_Imports.PickAndImport();
            if (ImGui::MenuItem("Textures or images...")) m_Imports.BringImages();
            ImGui::TextColored(c.textDim, "Several at once: Ctrl or Shift + click in the dialog, or drag files and folders here from the Explorer.");
            ImGui::TextColored(c.textDim, "Copied into the folder you are in, with everything the files need.");
            ImGui::EndPopup();
        }
        ImGui::SameLine();

        // ---- the group on the right: search, view, size, options
        const float searchW = 210.0f * scale;
        const float sliderW = m_ListView ? 0.0f : 96.0f * scale;
        const float gap = style.ItemSpacing.x;
        const float rightW = searchW + gap + frame * 2.0f + gap + (m_ListView ? 0.0f : sliderW + gap) + frame + gap;
        const float crumbsW = std::max(60.0f * scale, ImGui::GetContentRegionAvail().x - rightW);
        const float startX = ImGui::GetCursorPosX();

        // ---- breadcrumbs: Assets > textures > grass (the front ones are dropped when there is no room)
        struct Crumb { std::string name, path; };
        std::vector<Crumb> crumbs;
        crumbs.push_back({ m_View == View::Used ? "Used by this scene" : m_View == View::Favourites ? "Favourites" : m_View == View::Recent ? "Recent" : "Assets", "" });
        if (m_View == View::Folders)
        {
            std::string path;
            size_t start = 0;
            while (!m_Current.empty() && start <= m_Current.size())
            {
                const size_t slash = m_Current.find('/', start);
                const std::string part = m_Current.substr(start, slash == std::string::npos ? std::string::npos : slash - start);
                path = Assets::JoinFolder(path, part);
                crumbs.push_back({ part, path });
                if (slash == std::string::npos) break;
                start = slash + 1;
            }
        }
        const float chevron = 16.0f * scale;
        auto crumbWidth = [&](const Crumb& crumb) { return ImGui::CalcTextSize(crumb.name.c_str()).x + style.FramePadding.x * 2.0f + chevron; };
        size_t first = 0;
        float total = 0.0f;
        for (const Crumb& crumb : crumbs) total += crumbWidth(crumb);
        while (first + 1 < crumbs.size() && total + (first > 0 ? 24.0f * scale : 0.0f) > crumbsW)
            total -= crumbWidth(crumbs[first++]);

        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, style.ItemSpacing.y));
        if (first > 0)
        {
            if (ImGui::Button("...")) NavigateTo(crumbs[first - 1].path);
            ImGui::SameLine();
            const ImVec2 at = ImGui::GetCursorScreenPos();
            EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::ChevronRight, ImVec2(at.x + chevron * 0.5f, at.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
            ImGui::Dummy(ImVec2(chevron, frame));
            ImGui::SameLine();
        }
        for (size_t i = first; i < crumbs.size(); ++i)
        {
            const bool last = i + 1 == crumbs.size();
            ImGui::PushID(static_cast<int>(i));
            ImGui::PushStyleColor(ImGuiCol_Text, last ? c.text : c.textDim);
            if (ImGui::Button(crumbs[i].name.c_str()) && m_View == View::Folders) NavigateTo(crumbs[i].path);
            if (m_View == View::Folders) ctx.files.DropTarget(ctx, StoredFolder(ctx, crumbs[i].path));
            ImGui::PopStyleColor();
            ImGui::PopID();
            if (!last)
            {
                ImGui::SameLine();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::ChevronRight, ImVec2(at.x + chevron * 0.5f, at.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
                ImGui::Dummy(ImVec2(chevron, frame));
                ImGui::SameLine();
            }
        }
        ImGui::PopStyleVar();
        ImGui::PopStyleColor();

        ImGui::SameLine();
        ImGui::SetCursorPosX(startX + crumbsW);

        // ---- search (the field has room on its left for the magnifier)
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(26.0f * scale, style.FramePadding.y));
        ImGui::SetNextItemWidth(searchW);
        const ImVec2 fieldMin = ImGui::GetCursorScreenPos();
        ImGui::SetNextItemAllowOverlap();                    // the clear button sits inside the field and must get the click
        ImGui::InputTextWithHint("##search", searching ? "" : m_View == View::Used ? "Search the scene's files" : m_View == View::Favourites ? "Search the favourites" : m_View == View::Recent ? "Search the recent files" : "Search this folder and below", m_Filter, sizeof(m_Filter));
        ImGui::PopStyleVar();
        EditorIcons::Draw(ImGui::GetWindowDrawList(), Icon::Search, ImVec2(fieldMin.x + 14.0f * scale, fieldMin.y + frame * 0.5f), 14.0f * scale, BrowserUi::Tint(c.textDim));
        if (searching)
        {
            ImGui::SameLine(0.0f, 0.0f);
            ImGui::SetCursorScreenPos(ImVec2(fieldMin.x + searchW - frame, fieldMin.y));
            if (EditorIcons::Button("##clearSearch", Icon::Close, false, "Clear the search", frame)) m_Filter[0] = '\0';
        }
        ImGui::SetCursorScreenPos(ImVec2(fieldMin.x + searchW + gap, fieldMin.y));

        // ---- view
        if (EditorIcons::Button("##grid", Icon::Grid, !m_ListView, "Tiles")) m_ListView = false;
        ImGui::SameLine();
        if (EditorIcons::Button("##list", Icon::List, m_ListView, "List")) m_ListView = true;
        if (!m_ListView)
        {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(sliderW);
            ImGui::SliderFloat("##tileSize", &m_TileSize, 72.0f, 220.0f, "", ImGuiSliderFlags_NoInput);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("Tile size (Ctrl + mouse wheel over the tiles)");
        }
        ImGui::SameLine();
        if (EditorIcons::Button("##options", Icon::ChevronDown, false, "Options")) ImGui::OpenPopup("##optionsMenu");
        if (ImGui::BeginPopup("##optionsMenu"))
        {
            ImGui::MenuItem("Folder tree", nullptr, &m_ShowTree);
            ImGui::MenuItem("Details", nullptr, &m_ShowDetails);
            ImGui::Separator();
            if (ImGui::MenuItem("Generate model previews", nullptr, false, PreviewsPending() == 0)) GeneratePreviews();
            if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
                ImGui::SetTooltip("Imports every model that has no picture, draws it, and unloads it again.\nOne model per frame; the pictures are kept for the next session.");
            if (ImGui::MenuItem("Clear thumbnail cache")) m_Pictures.Clear();
            ImGui::EndPopup();
        }
    }

    void AssetsPanel::DrawChips(EditorContext& ctx)
    {
        const bool searching = m_Filter[0] != '\0';
        const bool folders = m_View == View::Folders;
        const auto counts = !folders ? m_Counts : Assets::CountByKind(m_Entries, m_Current, searching);
        auto at = [&](AssetKind k) { return static_cast<int>(counts[static_cast<size_t>(k)]); };
        const int content = at(AssetKind::Model) + at(AssetKind::Texture) + at(AssetKind::Skybox) + at(AssetKind::Scene) + at(AssetKind::Prefab) + at(AssetKind::Material) + at(AssetKind::MaterialGraph) + at(AssetKind::Font) + at(AssetKind::Sound);
        const int other = at(AssetKind::Shader) + at(AssetKind::Other);

        struct ChipInfo { Chip chip; const char* label; int count; };
        const ChipInfo chips[] = {
            { Chip::All,      "All",      folders ? content : content + other },
            { Chip::Models,   "Models",   at(AssetKind::Model) },
            { Chip::Textures, "Textures", at(AssetKind::Texture) },
            { Chip::Skyboxes, "Skyboxes", at(AssetKind::Skybox) },
            { Chip::Scenes,   "Scenes",   at(AssetKind::Scene) },
            { Chip::Prefabs,  "Prefabs",  at(AssetKind::Prefab) },
            { Chip::Materials, "Materials", at(AssetKind::Material) + at(AssetKind::MaterialGraph) },
            { Chip::Sounds,   "Sounds",   at(AssetKind::Sound) },
            { Chip::Other,    "Other",    other },
        };
        for (size_t i = 0; i < std::size(chips); ++i)
        {
            if (i > 0) ImGui::SameLine();
            if (BrowserUi::DrawChip(chips[i].label, chips[i].label, chips[i].count, m_Chip == chips[i].chip))
                m_Chip = chips[i].chip;
        }
        if (m_View == View::Used) DrawUsedHead(ctx);
        ImGui::Spacing();
    }

    void AssetsPanel::DrawBody(EditorContext& ctx, float height)
    {
        const float scale = EditorTheme::Scale();
        const float width = ImGui::GetContentRegionAvail().x;
        const float splitter = 6.0f * scale;
        const bool showTree = m_ShowTree && width > 520.0f * scale;
        const bool showDetails = m_ShowDetails && width > 760.0f * scale;

        if (showTree) m_TreeWidth = std::clamp(m_TreeWidth, 120.0f, std::max(120.0f, width / scale * 0.30f));
        if (showDetails) m_DetailsWidth = std::clamp(m_DetailsWidth, 220.0f, std::max(220.0f, width / scale * 0.40f));
        const float treeW = showTree ? m_TreeWidth * scale : 0.0f;
        const float detailsW = showDetails ? m_DetailsWidth * scale : 0.0f;
        const float centerW = std::max(80.0f * scale, width - treeW - detailsW - (showTree ? splitter : 0.0f) - (showDetails ? splitter : 0.0f));

        if (showTree)
        {
            if (BeginPane("##tree", ImVec2(treeW, height), 0.20f))
            {
                DrawSources(ctx);
                DrawFolderTree(ctx, m_TreeAll, true);
            }
            ImGui::EndChild();
            ImGui::SameLine(0.0f, 0.0f);
            Splitter("##splitTree", &m_TreeWidth, 120.0f, 600.0f, height, +1.0f);
            ImGui::SameLine(0.0f, 0.0f);
        }

        if (BeginPane("##content", ImVec2(centerW, height), 0.26f))
            DrawContent(ctx);
        ImGui::EndChild();

        if (showDetails)
        {
            ImGui::SameLine(0.0f, 0.0f);
            Splitter("##splitDetails", &m_DetailsWidth, 220.0f, 700.0f, height, -1.0f);
            ImGui::SameLine(0.0f, 0.0f);
            if (BeginPane("##details", ImVec2(detailsW, height), 0.20f))
                DrawDetails(ctx);
            ImGui::EndChild();
        }
        m_RevealCurrent = false;
    }

    // ---------------------------------------------------------------- left column
    void AssetsPanel::DrawSources(EditorContext& ctx)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        ImGui::TextColored(c.textDim, "SOURCES");
        if (SelectableWithIcon("Local", Icon::Folder, c.kindFolder, m_View == View::Folders)) NavigateTo(m_View != View::Folders ? m_Current : std::string());
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The '%s' folder of this project", m_Folder.path.c_str());

        const size_t missing = ctx.sceneAssets.MissingCount();
        if (SelectableWithIcon("Used by this scene", missing ? Icon::Warning : Icon::Check, missing ? c.danger : c.kindScene, m_View == View::Used)) Show(View::Used);
        if (ImGui::IsItemHovered())
        {
            if (missing) ImGui::SetTooltip("%s", SceneAssets::Describe(missing).c_str());
            else ImGui::SetTooltip("Every file the open scene uses, also the ones outside the project's folder");
        }
        const auto number = [&](const char* label, size_t count, const ImVec4& color)      // at the right end of the row
        {
            const std::string number = std::to_string(count);
            const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
            const float x = max.x - ImGui::CalcTextSize(number.c_str()).x - 4.0f * EditorTheme::Scale();
            if (x > min.x + ImGui::CalcTextSize(IconPad((std::string(label) + " ").c_str()).c_str()).x)
                ImGui::GetWindowDrawList()->AddText(ImVec2(x, min.y + (max.y - min.y - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(color), number.c_str());
        };
        number("Used by this scene", missing ? missing : m_Used.size(), missing ? c.danger : c.textDim);

        if (SelectableWithIcon("Favourites", Icon::Star, BrowserUi::StarColor(), m_View == View::Favourites)) Show(View::Favourites);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Files and folders you marked with the star. Drop some here to add them");
        number("Favourites", m_FavouriteNames.size(), c.textDim);
        if (ImGui::BeginDragDropTarget())
        {
            for (const char* type : { kModelPayload, PrefabTools::kPayload, kFilePayload, AssetFileTools::kFolderPayload })
                if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(type))
                    for (const std::string& path : PathPayload::Read(*payload))
                        if (const std::string name = m_Folder.Relative(AssetNames::FromStoredPath(path, ctx.projectRoot)); EntryNamed(name) || IsFolder(name)) m_Memory.SetFavourite(name, true);
            ImGui::EndDragDropTarget();
        }
        if (SelectableWithIcon("Recent", Icon::Clock, c.text, m_View == View::Recent)) Show(View::Recent);
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The files you used last: added to a scene, opened, or chosen for something");
        number("Recent", m_RecentNames.size(), c.textDim);
        if (ImGui::BeginPopupContextItem("##recentMenu"))
        {
            if (ImGui::MenuItem("Clear this list", nullptr, false, !m_Memory.Recent().empty())) m_Memory.ForgetRecent();
            ImGui::EndPopup();
        }

        // Not available yet: a remote source fills the same grid later (search and download, then it is a local asset).
        ImGui::BeginDisabled();
        SelectableWithIcon("Poly Haven", Icon::Cloud, c.kindSky, false);
        ImGui::EndDisabled();
        if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
            ImGui::SetTooltip("Coming later: search and download CC0 models, textures and HDRIs.");

        ImGui::Spacing();
        ImGui::TextColored(c.textDim, "FOLDERS");
    }

    // The line above the scene's files: what is wrong, and what can be done about all of it.
    void AssetsPanel::DrawUsedHead(EditorContext& ctx)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (const size_t missing = ctx.sceneAssets.MissingCount())
        {
            ImGui::TextColored(c.danger, "%s.", SceneAssets::Describe(missing).c_str());
            PropertyGrid::SameLineIfFits("The scene keeps what it says about them. Find one: others that were moved with it are found too.");
            ImGui::TextColored(c.textDim, "The scene keeps what it says about them. Find one: others that were moved with it are found too.");
        }
        if (const size_t bad = ctx.sceneAssets.UnreadableCount())
            ImGui::TextColored(c.warning, bad == 1 ? "1 file could not be read." : "%zu files could not be read.", bad);
        if (const size_t copying = ctx.sceneAssets.CopyingCount())
            ImGui::TextColored(c.textDim, copying == 1 ? "Copying a file into the project ..." : "Copying %zu files into the project ...", copying);
        else if (const size_t outside = ctx.sceneAssets.OutsideCount())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(c.warning, outside == 1 ? "1 file lies outside the project's folder." : "%zu files lie outside the project's folder.", outside);
            PropertyGrid::SameLineIfFits("Copy them into the project");
            if (ImGui::Button(outside == 1 ? "Copy it into the project###copyIn" : "Copy them into the project###copyIn")) ctx.sceneAssets.CopyAllIn(ctx);
            if (ImGui::IsItemHovered()) ImGui::SetTooltip("With everything they need, each into the assets folder for its kind. The scene then uses the copies;\nthe originals stay where they are. Undo points the scene at the originals again.");
        }
        if (const size_t back = ctx.sceneAssets.NotLoadedCount())
        {
            ImGui::AlignTextToFramePadding();
            ImGui::TextColored(c.warning, back == 1 ? "1 file is there, but the scene was opened without it." : "%zu files are there, but the scene was opened without them.", back);
            ImGui::SameLine();
            if (ImGui::Button("Load again")) ctx.sceneAssets.LoadAgain();
        }
    }

    void AssetsPanel::DrawFolderTree(EditorContext& ctx, const Assets::FolderNode& node, bool root)
    {
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const bool leaf = node.children.empty();
        const bool selected = node.path == m_Current && m_View == View::Folders;

        ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
        if (leaf) flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
        if (selected) flags |= ImGuiTreeNodeFlags_Selected;
        if (root) flags |= ImGuiTreeNodeFlags_DefaultOpen;
        if (m_RevealCurrent && !selected && Assets::IsSameOrInside(m_Current, node.path))
            ImGui::SetNextItemOpen(true);                        // a way was chosen elsewhere (breadcrumbs, a folder tile): show it

        ImGui::PushID(node.path.c_str());
        const std::string label = IconPad(root ? "Assets" : node.name.c_str());
        const bool open = ImGui::TreeNodeEx("##node", flags, "%s", label.c_str());
        const bool toggled = ImGui::IsItemToggledOpen();
        const bool clicked = ImGui::IsItemClicked();
        const ImVec2 min = ImGui::GetItemRectMin();
        DrawIconBeside(min, ImGui::GetItemRectSize().y, selected ? Icon::FolderOpen : Icon::Folder, c.kindFolder, ImGui::GetTreeNodeToLabelSpacing());
        if (clicked && !toggled) NavigateTo(node.path);
        DrawFolderMenu(ctx, node.path);

        if (open && !leaf)
        {
            for (const Assets::FolderNode& child : node.children)
                DrawFolderTree(ctx, child, false);
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    // What a folder is to the mouse, in the tree and as a tile: it can be dragged, takes what is dropped on it, and has a menu.
    void AssetsPanel::DrawFolderMenu(EditorContext& ctx, const std::string& folder, bool tile)
    {
        const std::string stored = StoredFolder(ctx, folder);
        const bool several = tile && m_Selection.Count() > 1 && m_Selection.Has(folder);
        if (!folder.empty() && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            if (tile) Drag(ctx, AssetFileTools::kFolderPayload, folder);
            else PathPayload::Set(AssetFileTools::kFolderPayload, { stored });
            if (several) ImGui::SetTooltip("%s\nDrop on a folder to move them there", Describe(AllChosen(ctx)).c_str());
            else ImGui::SetTooltip("%s\nDrop on a folder to move it there", folder.c_str());
            ImGui::EndDragDropSource();
        }
        ctx.files.DropTarget(ctx, stored);
        if (!ImGui::BeginPopupContextItem("##folderMenu")) return;
        if (several) { DrawChosenActions(ctx, AllChosen(ctx), true); ImGui::EndPopup(); return; }
        if (!folder.empty())
        {
            if (ImGui::MenuItem("Open")) NavigateTo(folder);
            ImGui::Separator();
        }
        ctx.files.DrawFolderItems(ctx, stored);
        if (!folder.empty())
        {
            ImGui::Separator();
            if (IsFolder(folder)) DrawFavouriteItem({ folder });
            ctx.files.DrawMenuItems(ctx, AssetFileTools::Target{ stored, true });
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Show in file explorer")) PlatformDialogs::RevealInFileBrowser(Utf8(fs::absolute(ToPath(folder.empty() ? m_Folder.path : FullPath(folder)))));
        ImGui::EndPopup();
    }

    // ---------------------------------------------------------------- the middle: tiles or rows
    void AssetsPanel::DrawContent(EditorContext& ctx)
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const ImGuiIO& io = ImGui::GetIO();

        const ImVec2 origin = ImGui::GetCursorPos();
        const float wide = ImGui::GetContentRegionAvail().x;
        if (m_Items.empty())
        {
            const bool searching = m_Filter[0] != '\0';
            ImGui::Dummy(ImVec2(0.0f, ImGui::GetContentRegionAvail().y * 0.30f));
            if (m_View == View::Favourites && m_FavouriteNames.empty())
            {
                CenteredText("There are no favourites yet.", c.text);
                CenteredText("Press the star of a file or folder, or drag it onto Favourites.", c.textDim);
            }
            else if (m_View == View::Recent && m_RecentNames.empty())
            {
                CenteredText("No files were used yet.", c.text);
                CenteredText("What you add to a scene, open, or choose for something is listed here.", c.textDim);
            }
            else if (m_View == View::Favourites || m_View == View::Recent)
                CenteredText(searching ? ("Nothing matches '" + std::string(m_Filter) + "'.").c_str() : "There is nothing of the kind chosen above.", c.textDim);
            else if (m_View == View::Used && m_Used.empty())
                CenteredText("The scene uses no files yet.", c.textDim);
            else if (m_View == View::Used)
                CenteredText(searching ? ("Nothing matches '" + std::string(m_Filter) + "'.").c_str() : "The scene uses nothing of the kind chosen above.", c.textDim);
            else if (m_Entries.empty())
            {
                CenteredText(("There is nothing in '" + m_Folder.path + "' yet.").c_str(), c.text);
                CenteredText("Put models, textures or skyboxes there, or use Import.", c.textDim);
            }
            else if (searching)
                CenteredText(("Nothing matches '" + std::string(m_Filter) + "'.").c_str(), c.text);
            else
                CenteredText("This folder has nothing of the kind chosen above.", c.textDim);
        }
        else
        {
            const float tile = m_TileSize * scale;
            const float gap = 8.0f * scale;
            const float width = ImGui::GetContentRegionAvail().x;

            if (ImGui::IsWindowHovered() && io.KeyCtrl && io.MouseWheel != 0.0f)
                m_TileSize = std::clamp(m_TileSize + io.MouseWheel * 10.0f, 72.0f, 220.0f);

            ImGuiListClipper clipper;
            if (m_ListView)
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, 2.0f * scale));
                clipper.Begin(static_cast<int>(m_Items.size()), BrowserUi::RowHeight() + 2.0f * scale);
                while (clipper.Step())
                    for (int i = clipper.DisplayStart; i < clipper.DisplayEnd && static_cast<size_t>(i) < m_Items.size(); ++i)
                        DrawItem(ctx, m_Items[static_cast<size_t>(i)], tile, width);
                ImGui::PopStyleVar();
            }
            else
            {
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
                const int columns = TileColumns(width, tile, gap);
                const int rows = (static_cast<int>(m_Items.size()) + columns - 1) / columns;
                clipper.Begin(rows, BrowserUi::TileHeight(tile) + gap);
                while (clipper.Step())
                    for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
                        for (int col = 0; col < columns; ++col)
                        {
                            const size_t index = static_cast<size_t>(row) * static_cast<size_t>(columns) + static_cast<size_t>(col);
                            if (index >= m_Items.size()) break;
                            if (col > 0) ImGui::SameLine();
                            DrawItem(ctx, m_Items[index], tile, width);
                        }
                ImGui::PopStyleVar();
            }
        }

        BoxSelect(origin, wide, m_TileSize * scale);              // (empty space: nothing is chosen)
        if (!m_PressedOn.empty() && !ImGui::IsMouseDown(ImGuiMouseButton_Left)) m_Selection.Set(std::exchange(m_PressedOn, {}));
        // right click: the import menu
        if (ImGui::BeginPopupContextWindow("##contentMenu", ImGuiPopupFlags_MouseButtonRight | ImGuiPopupFlags_NoOpenOverItems))
        {
            if (ImGui::MenuItem("Import models...")) m_Imports.PickAndImport();
            if (ImGui::MenuItem("Import textures or images...")) m_Imports.BringImages();
            ImGui::Separator();
            if (ImGui::MenuItem("Select all", "Ctrl+A", false, !m_Items.empty())) SelectAll();
            ImGui::Separator();
            if (m_View == View::Folders && ImGui::MenuItem("New material")) ShowMade(ctx, MaterialTools::MakeNew(ctx, StoredFolder(ctx, m_Current)));
            if (m_View == View::Folders) ctx.files.DrawFolderItems(ctx, StoredFolder(ctx, m_Current));
            if (ImGui::MenuItem("Refresh")) m_RescanPending = true;
            ImGui::EndPopup();
        }
    }

    void AssetsPanel::DrawItem(EditorContext& ctx, const GridItem& item, float tile, float rowWidth)
    {
        using BrowserUi::ItemVisual;

        // ---- a folder
        if (item.folder)
        {
            const Assets::FolderNode& node = *item.folder;
            ItemVisual v;
            v.isFolder = true;
            v.title = node.name;
            v.caption = std::to_string(node.itemCount) + (node.itemCount == 1 ? " item" : " items");
            v.detail = "";
            const std::string path = node.path;                    // (a copy: the menu may show another folder)
            v.selected = m_Selection.Has(path);
            v.canStar = true;
            v.starred = m_Memory.IsFavourite(path);
            ImGui::PushID(path.c_str());
            const BrowserUi::ItemResult r = m_ListView ? BrowserUi::DrawRow(v, rowWidth) : BrowserUi::DrawTile(v, tile);
            Pressed(path, r);
            if (r.star) m_Memory.SetFavourite(path, !v.starred);
            if (r.doubleClicked && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) NavigateTo(path);
            DrawFolderMenu(ctx, path, true);
            ImGui::PopID();
            return;
        }

        // ---- an asset
        const AssetEntry* shown = ShownAt(item.asset);
        if (!shown) return;                                        // the list is older than a rescan: the next frame has a new one
        const AssetEntry e = *shown;                               // (a copy: a menu may read the folder again, or show another list)
        const SceneAsset* used = UsedInfo(e);
        const std::string full = FullPath(e.path);
        const ImportedModel* imported = e.kind == AssetKind::Model ? ctx.models.Find(full) : nullptr;

        ThumbnailCache::Thumb thumb;
        if (!used || !used->missing) thumb = m_Pictures.Of(e);

        ItemVisual v;
        v.title = Title(e);
        v.caption = Caption(e);
        v.detail = Assets::FormatBytes(e.sizeBytes);
        v.kind = e.kind;
        v.thumb = thumb.Ready() ? thumb.texture : 0;
        v.thumbWidth = thumb.width;
        v.thumbHeight = thumb.height;
        v.loading = thumb.state == ThumbnailCache::State::Loading;
        v.failed = thumb.state == ThumbnailCache::State::Failed;
        v.selected = m_Selection.Has(e.path);
        v.canStar = EntryNamed(e.path) != nullptr && !(used && used->missing);
        v.starred = v.canStar && m_Memory.IsFavourite(e.path);
        v.badgeCheck = imported != nullptr;
        if (used)
        {
            v.missing = used->missing;
            if (used->missing)        { v.caption = "Missing"; v.detail.clear(); }
            else if (used->unreadable) { v.caption += " - not readable"; v.failed = true; v.badgeCheck = false; }
            else if (used->notLoaded) { v.caption += " - not loaded"; v.failed = true; v.badgeCheck = false; }
            else if (used->lacks)     { v.caption += " - a part is missing"; v.failed = true; v.badgeCheck = false; }
            else if (used->engine)    v.caption += " - engine";
            else if (used->outside)   v.caption += " - outside";
        }

        ImGui::PushID(e.path.c_str());
        const BrowserUi::ItemResult r = m_ListView ? BrowserUi::DrawRow(v, rowWidth) : BrowserUi::DrawTile(v, tile);
        Pressed(e.path, r);
        if (r.star) m_Memory.SetFavourite(e.path, !v.starred);
        if (r.doubleClicked && !ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyShift) PrimaryAction(ctx, e);
        const bool several = m_Selection.Count() > 1 && m_Selection.Has(e.path);

        // drag: a model onto the viewport adds it there
        if (!v.missing && ImGui::BeginDragDropSource(ImGuiDragDropFlags_SourceNoPreviewTooltip))
        {
            Drag(ctx, e.kind == AssetKind::Model ? kModelPayload : e.kind == AssetKind::Prefab ? PrefabTools::kPayload : kFilePayload, e.path);
            ImGui::BeginTooltip();
            if (v.thumb != 0)
            {
                const float side = 64.0f * EditorTheme::Scale();
                const ImVec2 at = ImGui::GetCursorScreenPos();
                BrowserUi::DrawContained(ImGui::GetWindowDrawList(), v.thumb, at, ImVec2(at.x + side, at.y + side), v.thumbWidth, v.thumbHeight, 4.0f);
                ImGui::Dummy(ImVec2(side, side));
                ImGui::SameLine();
            }
            ImGui::TextUnformatted(several ? Describe(AllChosen(ctx)).c_str() : v.title.c_str());
            ImGui::TextColored(EditorTheme::Colors().textDim, several ? (e.kind == AssetKind::Model || e.kind == AssetKind::Prefab ? "Drop on the viewport to add the models and prefabs" : "Drop on Favourites to add them there") : e.kind == AssetKind::Model ? "Drop on the viewport to add it, or on a model field"
                                                               : e.kind == AssetKind::Prefab ? "Drop on the viewport to place a copy"
                                                               : e.kind == AssetKind::Material ? "Drop on an object, or on a material in the Inspector"
                                                               : e.kind == AssetKind::MaterialGraph ? "Drop on a material's Graph in the Inspector"
                                                               : e.kind == AssetKind::Sound ? "Drop on the viewport to hear it from there, or on a Sound in the Inspector"
                                                               : e.kind == AssetKind::Font ? "Drop on a Screen text's Font in the Inspector"
                                                                                       : "Drop on a field that takes it (a material's or a terrain layer's texture ...)");
            if (TargetOf(ctx, e).Has()) ImGui::TextColored(EditorTheme::Colors().textDim, several ? "Drop on a folder to move them there" : "Drop on a folder to move it there");
            ImGui::EndTooltip();
            ImGui::EndDragDropSource();
        }

        if (ImGui::BeginPopupContextItem("##assetMenu"))
        {
            if (several) DrawChosenActions(ctx, AllChosen(ctx), true); else DrawAssetMenu(ctx, e);
            ImGui::EndPopup();
        }
        else if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip | ImGuiHoveredFlags_DelayNormal) && ImGui::BeginTooltip())
        {
            DrawTooltip(ctx, e);
            ImGui::EndTooltip();
        }
        ImGui::PopID();
    }

    // ---------------------------------------------------------------- the strip at the bottom, and the log it opens
    void AssetsPanel::DrawFooter(EditorContext& ctx)
    {
        (void)ctx;
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        const float frame = ImGui::GetFrameHeight();

        ImGui::BeginChild("##footer", ImVec2(0.0f, frame + 6.0f * scale), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);

        // left: counts and background work
        ImGui::AlignTextToFramePadding();
        const size_t folders = static_cast<size_t>(std::count_if(m_Items.begin(), m_Items.end(), [](const GridItem& g) { return g.folder != nullptr; }));
        const size_t assets = m_Items.size() - folders;
        ImGui::TextColored(c.textDim, "%zu %s", assets, assets == 1 ? "item" : "items");
        if (m_Selection.Count() > 1)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, " |  %zu selected", m_Selection.Count());
        }
        else if (const AssetEntry* selected = Selected())
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, " |  %s selected", selected->name.c_str());
        }
        if (m_Selection.Count() < 2 && assets + folders > 1 && m_Pictures.PreviewsAsked() == 0 && m_Pictures.Loading() == 0 && ImGui::GetWindowWidth() > 1000.0f * scale)
        {
            ImGui::SameLine();
            ImGui::TextColored(ImVec4(c.textDim.x, c.textDim.y, c.textDim.z, 0.6f), "   Ctrl / Shift + click or draw a box for several");
        }
        if (const size_t asked = m_Pictures.PreviewsAsked(); asked > 0)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.accent, "   Previews %zu / %zu", asked - std::min(asked, m_Pictures.PreviewsLeft()), asked);
            ImGui::SameLine();
            if (ImGui::SmallButton("Cancel")) m_Pictures.CancelPreviews();
        }
        else if (m_Pictures.Loading() > 0)
        {
            ImGui::SameLine();
            ImGui::TextColored(c.textDim, "   Loading pictures (%zu)", m_Pictures.Loading());
        }

        // right: the last log line; a click opens the log
        const float width = std::min(ImGui::GetWindowWidth() * 0.55f, 560.0f * scale);
        ImGui::SameLine();
        ImGui::SetCursorPosX(ImGui::GetWindowWidth() - width);
        const ImVec2 min = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##status", ImVec2(width, frame))) m_LogOpen = !m_LogOpen;
        ImDrawList* list = ImGui::GetWindowDrawList();
        if (ImGui::IsItemHovered()) list->AddRectFilled(min, ImVec2(min.x + width, min.y + frame), IM_COL32(255, 255, 255, 16), 4.0f * scale);

        Assets::LogSeverity severity = Assets::LogSeverity::Info;
        std::string text = "Ready";
        if (!m_Log.Lines().empty())
        {
            severity = m_Log.Lines().back().severity;
            text = m_Log.Lines().back().text;
        }
        const ImVec4& color = severity == Assets::LogSeverity::Error ? c.danger : severity == Assets::LogSeverity::Warning ? c.warning : c.textDim;
        const Icon icon = severity == Assets::LogSeverity::Error ? Icon::Error : severity == Assets::LogSeverity::Warning ? Icon::Warning : Icon::Info;
        EditorIcons::Draw(list, icon, ImVec2(min.x + 14.0f * scale, min.y + frame * 0.5f), 14.0f * scale, BrowserUi::Tint(color));
        const size_t warnings = m_Log.Count(Assets::LogSeverity::Warning), errors = m_Log.Count(Assets::LogSeverity::Error);
        std::string badges;
        if (errors > 0) badges += "  " + std::to_string(errors) + (errors == 1 ? " error" : " errors");
        if (warnings > 0) badges += "  " + std::to_string(warnings) + (warnings == 1 ? " warning" : " warnings");
        const float badgeW = badges.empty() ? 0.0f : ImGui::CalcTextSize(badges.c_str()).x;
        const float textX = min.x + 28.0f * scale;
        list->AddText(ImVec2(textX, min.y + (frame - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(color),
                      BrowserUi::FitText(text, width - 28.0f * scale - badgeW - 26.0f * scale).c_str());
        if (!badges.empty())
            list->AddText(ImVec2(min.x + width - badgeW - 22.0f * scale, min.y + (frame - ImGui::GetTextLineHeight()) * 0.5f), BrowserUi::Tint(c.textDim), badges.c_str());
        EditorIcons::Draw(list, m_LogOpen ? Icon::ChevronDown : Icon::ChevronRight, ImVec2(min.x + width - 10.0f * scale, min.y + frame * 0.5f), 12.0f * scale, BrowserUi::Tint(c.textDim));
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("The import log: click to %s", m_LogOpen ? "close it" : "open it");

        ImGui::EndChild();
    }

    void AssetsPanel::DrawLogDrawer()
    {
        const float scale = EditorTheme::Scale();
        const EditorTheme::Palette& c = EditorTheme::Colors();
        if (!BeginPane("##log", ImVec2(0.0f, 150.0f * scale), 0.26f)) { ImGui::EndChild(); return; }

        ImGui::TextColored(c.textDim, "IMPORT LOG");
        ImGui::SameLine();
        if (ImGui::SmallButton("Clear")) m_Log.Clear();
        ImGui::Separator();
        for (const Assets::LogLine& line : m_Log.Lines())
        {
            const ImVec4& color = line.severity == Assets::LogSeverity::Error   ? c.danger
                                : line.severity == Assets::LogSeverity::Warning ? c.warning : c.text;
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            ImGui::TextWrapped("%s", line.text.c_str());
            ImGui::PopStyleColor();
        }
        if (m_Log.Lines().size() != m_LogSeen)                    // new lines: keep the newest in view
        {
            ImGui::SetScrollHereY(1.0f);
            m_LogSeen = m_Log.Lines().size();
        }
        ImGui::EndChild();
    }
}
