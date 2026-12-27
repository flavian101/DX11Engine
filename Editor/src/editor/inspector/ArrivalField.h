#pragma once
#include <string>

namespace DXEngine
{
    struct EditorContext;

    // "Arrives at": which object of another scene one stands at when coming there, chosen from the names in that scene's file. A row of a property grid.
    class ArrivalField
    {
    public:
        // Marks its edits itself. 'scene': the file, as the project stores names.
        void Draw(EditorContext& ctx, std::string& arriveAt, const std::string& scene);
        // What is wrong with it ("" = nothing): the scene has no such object.
        static std::string Problem(const std::string& arriveAt, const std::string& scene);

    private:
        char m_Search[96] = {};
    };
}
