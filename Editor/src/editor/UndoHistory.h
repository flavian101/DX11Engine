#pragma once
#include "EditorContext.h"
#include "scene/SceneParts.h"
#include "scene/SceneSnapshot.h"
#include "assets/RenamedFiles.h"
#include <memory>
#include <string>
#include <vector>

namespace DXEngine
{
    // ==================================================================
    // UndoHistory: the scene's states, one per finished edit, kept as text in pieces (SceneParts), with a position in them.
    // Undo and Redo move the position and put that state back: what is different in it, and nothing else.
    //
    //     history.Reset(scene, bridge);          // the scene as it is now is step 0
    //     ... the user edits ...
    //     history.Record(scene, bridge);         // an edit is finished: the scene as it is now is a new step (no-op when unchanged)
    //     history.Undo(ctx, bridge, keep);       // the step before; Redo: the step after
    //
    // Why snapshots and not commands: every way of changing a scene (a property, a gizmo, a menu, a drag in the hierarchy, code
    // that a game system runs) is undone the same way and nothing has to be written twice for it. States share every piece that is
    // the same in them (an entity, a material), so a step costs what was changed in it. The price is that the scene is written once to
    // find out what that is: a step is recorded when a gesture ENDS (a drag is one step), never per frame. The history is limited
    // (steps and bytes: the oldest go first).
    //
    // Putting only the difference back is quick and leaves alone everything that did not change. It is checked afterwards: a scene that does
    // not say what the state says is made anew as a whole from it, as Stop does with a play session's (Outcome::whole).
    //
    // Like a play session's snapshot, a state is recorded only when the scene can be written back COMPLETELY: otherwise an undo
    // would silently drop an attachment (a mesh made by code, with no name a file could use). Then the history is cleared and
    // says why; the next Record or Reset starts a new one when the scene can be written again.
    //
    // Assets are not part of a step (principle 3): a mesh, a texture or an imported model's own material is found again by name,
    // so a change made to one of those is not undone. A scene's own materials are.
    //
    // Entity handles may die with an Undo / Redo: one that was deleted and is back has another one, and after Outcome::whole all have. The whole selection is
    // kept by id (the entities that are not in that state drop out of it), and 'keep' is for the host's own (expanded rows, the stress-test parent): they come
    // back in Outcome::kept in the same order, invalid where the entity is not in that state. An entity that keeps its handle may have other values:
    // EditorContext::putBack counts up, for who has worked something out from them.
    // ==================================================================
    class UndoHistory
    {
    public:
        struct Limits
        {
            size_t maxSteps = 128;                      // states kept, the current one and the redo ones included
            size_t maxBytes = 96u * 1024u * 1024u;      // all they take together (the newest state is always kept)
        };

        struct Outcome
        {
            bool ok = false;                            // Reset / Record: the history is active. Undo / Redo: the scene was put back.
            bool changed = false;                       // Record: a new step was added
            std::string error;
            std::vector<std::string> warnings;          // what could not be written (Reset / Record) or loaded back (Undo / Redo)
            std::vector<Entity> kept;                   // Undo / Redo: 'keep', found again
            size_t touched = 0;                         // Undo / Redo: how many entities were made, taken away or changed
            bool whole = false;                         // Undo / Redo: the whole scene was made anew ...
            std::string why;                            // ... because of this
        };

        UndoHistory() = default;
        explicit UndoHistory(Limits limits) : m_Limits(limits) {}

        // The scene as it is now becomes the only step. Not ok (and no history) when it cannot be written back completely.
        Outcome Reset(Scene& scene, IAssetBridge& bridge);

        // The scene as it is now becomes the newest step when it differs from the current one; steps that were undone are dropped.
        // Not ok when the scene cannot be written back completely: the history is cleared (see above). Does nothing without a history.
        Outcome Record(Scene& scene, IAssetBridge& bridge);

        // The history before / after the current step; the scene gets that state. Nothing to undo / redo: not ok, nothing changes.
        Outcome Undo(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep = {});
        Outcome Redo(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep = {});

        // Files have other names now (FileMoves), and what is loaded is known by those (LoadedNames, PrefabLibrary::Renamed). No step: every state of
        // the history says the new names from here on, so undo never brings an old one back. 'changed': the scene's contents were made anew for it.
        Outcome Rename(EditorContext& ctx, IAssetBridge& bridge, const RenamedFiles& renamed, const std::vector<Entity>& keep = {});

        bool IsActive() const { return !m_States.empty(); }
        bool CanUndo() const { return m_Index > 0; }
        bool CanRedo() const { return IsActive() && m_Index + 1 < m_States.size(); }
        size_t Steps() const { return m_States.size(); }
        size_t Position() const { return m_Index; }          // 0 = the oldest state kept
        size_t Bytes() const;
        // Changes whenever the scene's recorded state does (a new step, undo, redo, reset, clear): what was worked out from the scene's
        // text (does it differ from the saved file?) holds until it changes.
        uint64_t Version() const { return m_Version; }
        // Which state the scene is in: undo comes back to the same number, so "is it as it was then?" can be asked. (Without a history: another
        // number with every edit.)
        uint64_t State() const { return IsActive() ? m_States[m_Index].number : ~m_Version; }
        // The scene at the current step; null without a history. To be compared with states that were taken by the same Taker.
        const SceneParts* StateNow() const { return IsActive() ? &m_States[m_Index].scene : nullptr; }
        const std::shared_ptr<SceneTaker>& Taker() const { return m_Taker; }
        // The scene's text at the current step, put together when it is asked for; null without a history. (Valid until the next change to it.)
        const std::string* Text() const;
        void Clear() { m_States.clear(); m_Index = 0; m_Text.clear(); ++m_Version; }

    private:
        Outcome Step(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep, size_t target);
        void Trim();

        Limits m_Limits;
        struct Kept
        {
            SceneParts scene;
            uint64_t number = 0;                             // State()
        };

        std::shared_ptr<SceneTaker> m_Taker = std::make_shared<SceneTaker>();      // (stays through Clear: others may have states of it)
        std::vector<Kept> m_States;
        uint64_t m_LastNumber = 0;
        size_t m_Index = 0;
        uint64_t m_Version = 0;
        mutable std::string m_Text;                          // Text(), once somebody asked ...
        mutable uint64_t m_TextOf = 0;                       // ... as of this version
    };
}
