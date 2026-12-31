#pragma once
// ============================================================================
// PhysicsLayersWindow: the project's physics layers (physics/PhysicsLayers.h) as a table of ticks: who meets whom. Layers are added, renamed and removed here; which one
// an object is on is said in its Inspector (inspector/LayerField.h). They belong to the project (.dxproject), and Build Game gives them to the game.
// View > Physics layers. A game that runs keeps the table it started with.
// ============================================================================
#include "ProjectSetting.h"
#include <functional>
#include <string>

namespace DXEngine
{
    class Scene;

    class PhysicsLayersWindow
    {
    public:
        static constexpr const char* kWindowTitle = "Physics layers";
        // Of the project in that folder. Reads its file when it changed.
        const PhysicsLayers& Of(const std::string& projectRoot) { return m_Layers.Of(projectRoot); }
        // Once a frame, inside the ImGui frame. 'scene' may be null. 'log': what could not be written.
        void OnImGui(const std::string& projectRoot, Scene* scene, bool playing, bool& open, const std::function<void(const std::string&)>& log);

        // How many objects of a scene name that layer.
        static size_t UsedBy(Scene& scene, const std::string& id);

    private:
        void Table(Scene* scene);
        void NewOne();
        bool Taken(const std::string& name, int but = -1) const;

        ProjectSetting<PhysicsLayers> m_Layers{ &ProjectInfo::Game::layers, "physics layers" };
        char m_New[64] = "";                                 // the name of the next one
        std::string m_Name;                                  // the one being typed
        int m_Naming = -1;                                   // whose
    };
}
