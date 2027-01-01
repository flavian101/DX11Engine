#include "dxpch.h"
#include "UndoHistory.h"

namespace DXEngine
{
    UndoHistory::Outcome UndoHistory::Reset(Scene& scene, IAssetBridge& bridge)
    {
        Clear();
        Outcome out;
        SceneParts now = SceneParts::Take(scene, bridge, m_Materials, m_Pieces, nullptr, out.warnings);
        if (!out.warnings.empty())
        {
            out.error = "the scene cannot be written back completely";
            return out;
        }
        m_States.push_back({ std::move(now), ++m_LastNumber });
        m_Index = 0;
        out.ok = true;
        return out;
    }

    UndoHistory::Outcome UndoHistory::Record(Scene& scene, IAssetBridge& bridge)
    {
        Outcome out;
        if (!IsActive()) { out.error = "there is no history"; return out; }

        SceneParts now = SceneParts::Take(scene, bridge, m_Materials, m_Pieces, &m_States[m_Index].scene, out.warnings);
        if (!out.warnings.empty())
        {
            Clear();                                        // an undo could not bring everything back: better none than a lossy one
            out.error = "the scene cannot be written back completely: undo is off";
            return out;
        }

        out.ok = true;
        if (now.Same(m_States[m_Index].scene)) return out;  // nothing changed (a click that edited nothing)

        m_States.resize(m_Index + 1);                       // what was undone can no longer be redone
        m_States.push_back({ std::move(now), ++m_LastNumber });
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

        // A handle may die with this: remember the selection and the host's entities by id.
        SceneSnapshot pins;
        const std::vector<Entity> selected = ctx.selection.All();       // the whole selection, in order: the last one is the primary
        for (const Entity& e : selected) pins.Pin(*ctx.scene, e);
        for (const Entity& e : keep) pins.Pin(*ctx.scene, e);

        // The scene as it is, whatever changed it: nothing that no step knows of stays behind.
        const SceneParts& then = m_States[target].scene;
        std::vector<std::string> unwritten;
        const SceneParts now = SceneParts::Take(*ctx.scene, bridge, m_Materials, m_Pieces, &m_States[m_Index].scene, unwritten);
        SceneParts::Result back;
        if (unwritten.empty()) back = SceneParts::PutBack(*ctx.scene, bridge, m_Materials, now, then);
        else back.why = unwritten.front();
        out.warnings = std::move(back.warnings);
        out.touched = back.touched;
        if (!back.ok)
        {
            SceneSnapshot::RestoreResult all = SceneSnapshot::RestoreText(then.Text(), *ctx.scene, bridge);
            out.warnings = std::move(all.warnings);
            out.whole = true;
            out.why = std::move(back.why);
            out.touched = all.entities;
            if (!all.ok)
            {
                out.error = std::move(all.error);           // the position stays
                out.kept = keep;
                return out;
            }
            for (const auto& [number, material] : all.materials) m_Materials.Is(number, material);
        }
        ++ctx.putBack;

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

    UndoHistory::Outcome UndoHistory::Rename(EditorContext& ctx, IAssetBridge& bridge, const RenamedFiles& renamed, const std::vector<Entity>& keep)
    {
        Outcome out;
        out.kept = keep;
        if (!IsActive() || !ctx.scene) { out.error = "there is no history"; return out; }
        SceneParts::Done done;                                      // (a piece that many states share is read once)
        for (Kept& state : m_States) state.scene.Rewrite([&](const std::string& text) { return renamed.In(text); }, m_Pieces, done);
        done.clear();
        ++m_Version;

        // What is loaded goes by the new names already (LoadedNames): then the scene says what its state says, and nothing is to be done.
        SceneParts now;
        std::vector<std::string> unwritten;
        const auto says = [&]
        {
            unwritten.clear();
            now = SceneParts::Take(*ctx.scene, bridge, m_Materials, m_Pieces, &m_States[m_Index].scene, unwritten);
            return now.Same(m_States[m_Index].scene);
        };
        if (says()) { out.ok = true; return out; }
        // Something it only keeps the text of names one of the files: what says it is made anew from the state, as Undo does it.
        out = Step(ctx, bridge, keep, m_Index);
        if (!out.ok) return out;
        out.changed = true;
        if (!says() && unwritten.empty())                           // (what was missing may be there by now)
        {
            m_States[m_Index].scene = std::move(now);
            ++m_Version;
        }
        return out;
    }

    size_t UndoHistory::Bytes() const
    {
        size_t bytes = m_Pieces.Bytes();
        for (const Kept& state : m_States) bytes += state.scene.ListBytes();
        return bytes;
    }

    const std::string* UndoHistory::Text() const
    {
        if (!IsActive()) return nullptr;
        if (m_TextOf != m_Version || m_Text.empty()) { m_Text = m_States[m_Index].scene.Text(); m_TextOf = m_Version; }
        return &m_Text;
    }

    void UndoHistory::Trim()
    {
        // drop the oldest states while there are too many or they take too much; the newest one always stays
        while (m_States.size() > 1 && (m_States.size() > m_Limits.maxSteps || Bytes() > m_Limits.maxBytes))
        {
            m_States.erase(m_States.begin());
            m_Index = m_Index > 0 ? m_Index - 1 : 0;
        }
    }
}
