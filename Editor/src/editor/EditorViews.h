#pragma once
#include <DirectXMath.h>
#include <string>
#include <vector>

namespace DXEngine
{
    class RenamedFiles;

    // Where the editor camera was in a scene: reopen the scene and it looks from there again.
    struct EditorView
    {
        DirectX::XMFLOAT3 position{ 0.0f, 0.0f, 0.0f };
        DirectX::XMFLOAT3 rotation{ 0.0f, 0.0f, 0.0f };      // pitch, yaw, roll (Camera::GetRotationFloat3)
        float flySpeed = 20.0f;
    };

    // ==================================================================
    // EditorViews: the editor camera of each scene, kept in .editor/editor_views.ini in the project, not in the scene file (the game
    // has its own cameras). One line per scene, the most recent first, at most kMostScenes:
    //     <x y z> <pitch yaw roll> <fly speed> <scene path, as EditorPrefs::lastScene stores it>
    // Parsing is forgiving like EditorPrefs: a line that does not read is skipped.
    // ==================================================================
    class EditorViews
    {
    public:
        static constexpr size_t kMostScenes = 64;

        static EditorViews Parse(const std::string& text);
        std::string Format() const;

        static EditorViews Load(const char* path = ".editor/editor_views.ini");     // a missing file: none known
        void Save(const char* path = ".editor/editor_views.ini") const;    // a failed write is ignored (the folder is made)

        const EditorView* Find(const std::string& scene) const;
        void Set(const std::string& scene, const EditorView& view);        // it becomes the most recent
        void Renamed(const RenamedFiles& renamed);                         // the scenes among them keep their view
        size_t Count() const { return m_Entries.size(); }

    private:
        struct Entry { std::string scene; EditorView view; };
        std::vector<Entry> m_Entries;
    };
}
