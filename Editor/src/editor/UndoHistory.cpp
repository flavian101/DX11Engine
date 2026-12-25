#include "dxpch.h"
#include "UndoHistory.h"

namespace DXEngine
{
    UndoHistory::Outcome UndoHistory::Reset(Scene& scene, IAssetBridge& bridge)
    {
        Clear();
        Outcome out;
        SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge, { .snapshot = true });
        if (!saved.warnings.empty())
        {
            out.error = "the scene cannot be written back completely";
            out.warnings = std::move(saved.warnings);
            return out;
        }
        m_Bytes = saved.text.size();
        m_States.push_back({ std::move(saved.text), ++m_LastNumber, 0 });
        m_Index = 0;
        out.ok = true;
        return out;
    }

    UndoHistory::Outcome UndoHistory::Record(Scene& scene, IAssetBridge& bridge)
    {
        Outcome out;
        if (!IsActive()) { out.error = "there is no history"; return out; }

        SceneSerializer::SaveResult saved = SceneSerializer::Save(scene, bridge, { .snapshot = true });
        if (!saved.warnings.empty())
        {
            Clear();                                        // an undo could not bring everything back: better none than a lossy one
            out.error = "the scene cannot be written back completely: undo is off";
            out.warnings = std::move(saved.warnings);
            return out;
        }

        out.ok = true;
        if (saved.text == m_States[m_Index].text) return out;     // nothing changed (a click that edited nothing)

        while (m_States.size() > m_Index + 1)               // what was undone can no longer be redone
        {
            m_Bytes -= m_States.back().text.size();
            m_States.pop_back();
        }
        m_Bytes += saved.text.size();
        m_States.push_back({ std::move(saved.text), ++m_LastNumber, m_Renames.size() });
        m_Index = m_States.size() - 1;
        Trim();
        ++m_Version;
        out.changed = true;
        return out;
    }

    UndoHistory::Outcome UndoHistory::Undo(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep)
    {
        if (!CanUndo()) { Outcome out; out.error = "nothing to undo"; return out; }
        return Step(ctx, bridge, keep, m_Index - 1);
    }

    UndoHistory::Outcome UndoHistory::Redo(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep)
    {
        if (!CanRedo()) { Outcome out; out.error = "nothing to redo"; return out; }
        return Step(ctx, bridge, keep, m_Index + 1);
    }

    UndoHistory::Outcome UndoHistory::Step(EditorContext& ctx, IAssetBridge& bridge, const std::vector<Entity>& keep, size_t target)
    {
        Outcome out;
        if (!ctx.scene) { out.error = "there is no scene"; return out; }

        // Handles die with the restore: remember the selection and the host's entities by id.
        SceneSnapshot pins;
        const std::vector<Entity> selected = ctx.selection.All();       // the whole selection, in order: the last one is the primary
        for (const Entity& e : selected) pins.Pin(*ctx.scene, e);
        for (const Entity& e : keep) pins.Pin(*ctx.scene, e);

        TellNames(m_States[target]);
        SceneSnapshot::RestoreResult back = SceneSnapshot::RestoreText(m_States[target].text, *ctx.scene, bridge);
        out.warnings = std::move(back.warnings);
        if (!back.ok)
        {
            out.error = std::move(back.error);              // the scene is untouched and so is the position
            out.kept = keep;
            return out;
        }

        m_Index = target;
        ++m_Version;
        std::vector<Entity> stillThere;                                  // the selected entities that exist in that state; the primary is the same one if it does
        for (size_t i = 0; i < selected.size(); ++i)
        {
            const Entity e = pins.Pinned(*ctx.scene, i);
            if (e.IsValid()) stillThere.push_back(e);
        }
        ctx.selection.SetMany(stillThere);
        out.kept.reserve(keep.size());
        for (size_t i = 0; i < keep.size(); ++i) out.kept.push_back(pins.Pinned(*ctx.scene, selected.size() + i));
        out.ok = true;
        return out;
    }

    void UndoHistory::TellNames(Kept& state)
    {
        m_Bytes -= state.text.size();
        for (; state.names < m_Renames.size(); ++state.names) state.text = m_Renames[state.names].In(state.text);
        m_Bytes += state.text.size();
    }

    UndoHistory::Outcome UndoHistory::Rename(EditorContext& ctx, IAssetBridge& bridge, const RenamedFiles& renamed, const std::vector<Entity>& keep)
    {
        Outcome out;
        out.kept = keep;
        if (!IsActive() || !ctx.scene) { out.error = "there is no history"; return out; }
        m_Renames.push_back(renamed);
        Kept& now = m_States[m_Index];
        TellNames(now);
        ++m_Version;

        // What is loaded goes by the new names already (LoadedNames): then the scene says what its state says, and nothing is to be done.
        const auto says = [&](SceneSerializer::SaveResult& saved) { saved = SceneSerializer::Save(*ctx.scene, bridge, { .snapshot = true }); return saved.text == now.text; };
        SceneSerializer::SaveResult saved;
        if (says(saved)) { out.ok = true; return out; }
        // Something it only keeps the text of names one of the files: the scene is made anew from its state, as Undo does it.
        out = Step(ctx, bridge, keep, m_Index);
        if (!out.ok) return out;
        out.changed = true;
        if (!says(saved) && saved.warnings.empty())                 // (what was missing may be there by now)
        {
            m_Bytes += saved.text.size() - now.text.size();
            now.text = std::move(saved.text);
            ++m_Version;
        }
        return out;
    }

    void UndoHistory::Trim()
    {
        // drop the oldest states while there are too many or too much text; the newest one always stays
        size_t drop = 0;
        size_t bytes = m_Bytes;
        while (m_States.size() - drop > 1 && (m_States.size() - drop > m_Limits.maxSteps || bytes > m_Limits.maxBytes))
        {
            bytes -= m_States[drop].text.size();
            ++drop;
        }
        if (drop == 0) return;
        m_States.erase(m_States.begin(), m_States.begin() + drop);
        m_Bytes = bytes;
        m_Index = m_Index >= drop ? m_Index - drop : 0;
    }
}
