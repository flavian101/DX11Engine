#pragma once
#include "scene/Scene.h"
#include "core/Uuid.h"
#include <DirectXMath.h>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    class Material;
    struct EditorContext;

    // ==================================================================
    // KeyframePreview: the scene as it is at another moment of an animation (KeyframesComponent), while somebody works on it in the Timeline.
    //
    // What is seen then is not what the scene IS: the file, Undo, a copy, a prefab and the game must all see time 0. So everything that writes the scene
    // down puts it at rest first:
    //
    //     Update      once a frame, before the panels: who is shown; plays
    //     (the panels, the gizmo: they work on what is seen)
    //     BeginStep   an edit is over: what was changed gets a key (recording) or moves the whole animation, and the scene is at rest: record the step now
    //     Show        what is seen is back
    //
    //     AtRest      for something that only reads the scene in between (saving): at rest while it lives
    //     Rest        for something that makes the scene anew (Undo, the game)
    // ==================================================================
    class KeyframePreview
    {
    public:
        // 'open': the Timeline is there to be seen. It shows the entity that is selected.
        void Update(EditorContext& ctx, bool open, float seconds);
        void BeginStep(EditorContext& ctx);
        void Rest(EditorContext& ctx);
        void Show(EditorContext& ctx);

        // Whose animation it is; invalid when nothing is selected. It may have no KeyframesComponent (yet).
        Entity Shown(EditorContext& ctx) const;

        float Time() const { return m_Time; }
        void  SetTime(EditorContext& ctx, float seconds);           // stops playing
        bool  Playing() const { return m_Playing; }
        void  Play(EditorContext& ctx);                             // from where it is, or from the start when that is the end
        void  Stop() { m_Playing = false; }
        bool  Recording() const { return m_Recording; }
        void  Record(EditorContext& ctx, bool on);
        bool  Together() const { return m_Together; }
        void  SetTogether(EditorContext& ctx, bool on);             // the others of the same thing (everything under the same root) move along
        // Its keys were changed: what is seen follows.
        void  KeysChanged(EditorContext& ctx) { m_Stale = true; Show(ctx); }

        class AtRest
        {
        public:
            explicit AtRest(EditorContext& ctx);
            ~AtRest();
            AtRest(const AtRest&) = delete;
            AtRest& operator=(const AtRest&) = delete;
        private:
            struct Value { Entity entity; std::string property; DirectX::XMFLOAT4 value; };
            std::vector<Entity> m_Entities;
            std::vector<Value>  m_Values;
        };

    private:
        bool TakeEdits(EditorContext& ctx);                          // true: something was put back where its keys say
        void Look(Entity entity);                                    // remembers what it is like now
        void Forget(EditorContext& ctx);
        std::vector<Entity> Others(EditorContext& ctx, Entity entity) const;

        Uuid   m_Entity{};
        Entity m_Handle{};                                           // (the same one, made anew by Undo, may be another one)
        uint64_t m_PutBack = 0;                                      // EditorContext::putBack, when what is seen was worked out
        float  m_Time = 0.0f;
        float  m_Seconds = 0.0f;                                     // since it began to play
        bool   m_Open = false, m_Playing = false, m_Recording = false, m_Together = false;
        bool   m_Stale = true;                                       // what is seen is not m_Time (any more)
        std::map<std::string, DirectX::XMFLOAT4> m_Seen;
        std::vector<std::shared_ptr<Material>> m_Materials;
    };
}
