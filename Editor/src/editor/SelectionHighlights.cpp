#include "dxpch.h"
#include "SelectionHighlights.h"
#include "EditorSelection.h"
#include <algorithm>
#include <unordered_map>

namespace DXEngine::SelectionHighlights
{
    std::vector<Highlight> Build(Scene& scene, const EditorSelection& selection, Entity hovered, size_t limit)
    {
        std::unordered_map<uint32_t, HighlightStyle> styles;     // the strongest style each entity gets
        std::vector<Entity> stack;
        const auto mark = [&](Entity root, HighlightStyle style)
        {
            if (!root.IsValid()) return;
            stack.assign(1, root);
            while (!stack.empty() && styles.size() < limit)
            {
                const Entity e = stack.back();
                stack.pop_back();
                HighlightStyle& s = styles[static_cast<uint32_t>(e.Id())];
                s = std::max(s, style);
                for (Entity c = scene.FirstChild(e); c; c = scene.NextSibling(c)) stack.push_back(c);
            }
        };

        const Entity primary = selection.Get();
        for (const Entity e : selection.All())
            mark(e, e == primary ? HighlightStyle::Primary : HighlightStyle::Selected);
        if (hovered.IsValid() && !selection.Is(hovered)) mark(hovered, HighlightStyle::Hover);

        std::vector<Highlight> out;
        out.reserve(styles.size());
        for (const auto& [entity, style] : styles) out.push_back(Highlight{ entity, style });
        return out;
    }
}
