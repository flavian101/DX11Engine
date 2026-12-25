#pragma once
// ============================================================================
// MaterialGraphAsset: ONE graph that many materials draw with (a *.dxgraph file, MaterialGraphLibrary). A material holds it and has at most its own
// values for some of its nodes (Material::SetGraph), so changing the graph shows everywhere at once.
//
// Whoever draws with it looks at two numbers: Version() (something changed: the numbers a material sends) and CodeVersion() (the HLSL is another
// one: a shader has to be made). Dragging a value only changes the first.
// ============================================================================
#include "MaterialGraph.h"
#include "MaterialGraphCode.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <utility>

namespace DXEngine
{
    class MaterialGraphAsset
    {
    public:
        explicit MaterialGraphAsset(MaterialGraph graph = MaterialGraph::Empty(), std::string file = {})
            : m_Id(NextId()), m_File(std::move(file)), m_Graph(std::move(graph)), m_Code(GenerateMaterialGraph(m_Graph)) {}
        MaterialGraphAsset(const MaterialGraphAsset&) = delete;
        MaterialGraphAsset& operator=(const MaterialGraphAsset&) = delete;

        const MaterialGraph& Graph() const { return m_Graph; }
        void Set(MaterialGraph graph)
        {
            m_Graph = std::move(graph);
            MaterialGraphCode code = GenerateMaterialGraph(m_Graph);
            if (!(code == m_Code) || code.problems.empty() != m_Code.problems.empty()) ++m_CodeVersion;
            m_Code = std::move(code);
            ++m_Version;
        }

        const MaterialGraphCode& Code() const { return m_Code; }
        // Nothing is made of it, and nothing is wrong: the material looks as without it. (With something wrong, the version before stays.)
        bool DoesNothing() const { return m_Code.text.empty() && m_Code.problems.empty(); }
        uint64_t Id() const { return m_Id; }                 // no other graph of this run had it or will have it
        uint32_t Version() const { return m_Version; }       // (from 1)
        uint32_t CodeVersion() const { return m_CodeVersion; }

        const std::string& File() const { return m_File; }   // "assets/materials/dissolve.dxgraph"
        void SetFile(std::string file) { m_File = std::move(file); }

    private:
        static uint64_t NextId() { static std::atomic<uint64_t> last{ 0 }; return ++last; }

        uint64_t          m_Id;
        std::string       m_File;
        MaterialGraph     m_Graph;
        MaterialGraphCode m_Code;
        uint32_t          m_Version = 1, m_CodeVersion = 1;
    };
}
