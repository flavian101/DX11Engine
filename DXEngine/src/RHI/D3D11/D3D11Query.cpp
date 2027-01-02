#include "dxpch.h"
#include "D3D11Query.h"
#include <cstring>

namespace DXEngine::RHI
{
    namespace
    {
        // 'S_OK' when the GPU is done. DONOTFLUSH: polling must not force a flush every call; the frame's Present does.
        bool Done(ID3D11DeviceContext* context, ID3D11Query* query, void* data, UINT size)
        {
            return context->GetData(query, data, size, D3D11_ASYNC_GETDATA_DONOTFLUSH) == S_OK;
        }
    }

    D3D11Query::D3D11Query(ID3D11Device* device, ID3D11DeviceContext* context, const QueryDesc& desc)
        : m_Context(context), m_DebugName(desc.debugName)
    {
        if (!device || !context || desc.count == 0)
            return;
        m_Slots.resize(desc.count);
        m_Valid = Make(device);
        m_Forgotten = false;
        if (!m_Valid && Gone(device))
        {
            Drop();
            m_Valid = true;
        }
    }

    void D3D11Query::Drop()
    {
        for (auto& slot : m_Slots) slot.Reset();
        m_Disjoint.Reset();
        m_Context = nullptr;
    }

    bool D3D11Query::Make(ID3D11Device* device)
    {
        D3D11_QUERY_DESC qd = {};
        qd.Query = D3D11_QUERY_TIMESTAMP;
        for (auto& slot : m_Slots)
            if (FAILED(device->CreateQuery(&qd, slot.ReleaseAndGetAddressOf())))
                return false;

        D3D11_QUERY_DESC dd = {};
        dd.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        if (FAILED(device->CreateQuery(&dd, m_Disjoint.ReleaseAndGetAddressOf())))
            return false;
        m_Issued.assign(m_Slots.size(), false);
        m_DisjointIssued = false;
        m_Forgotten = true;
        ComPtr<ID3D11DeviceContext> context;
        device->GetImmediateContext(context.GetAddressOf());
        m_Context = context.Get();
        return true;
    }

    void D3D11Query::Begin()
    {
        if (!m_Valid || !m_Context) return;
        m_Forgotten = false;
        m_Context->Begin(m_Disjoint.Get());
        m_DisjointIssued = false;
        std::fill(m_Issued.begin(), m_Issued.end(), false);
    }

    void D3D11Query::End()
    {
        if (!m_Valid || !m_Context || m_Forgotten) return;     // (an interval that was begun on the old device)
        m_Context->End(m_Disjoint.Get());
        m_DisjointIssued = true;
    }

    void D3D11Query::WriteTimestamp(uint32_t slot)
    {
        if (!m_Valid || !m_Context || m_Forgotten || slot >= m_Slots.size()) return;
        m_Context->End(m_Slots[slot].Get());
        m_Issued[slot] = true;
    }

    bool D3D11Query::SlotReady(uint32_t slot) const
    {
        if (!m_Issued[slot]) return true;                   // never written: nothing to wait for
        UINT64 ticks;
        return Done(m_Context, m_Slots[slot].Get(), &ticks, sizeof(ticks));
    }

    bool D3D11Query::IsReady() const
    {
        if (!m_Valid || !m_Context) return false;
        if (m_Forgotten) return true;
        if (!m_DisjointIssued) return false;                // the interval was never closed
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint;
        if (!Done(m_Context, m_Disjoint.Get(), &disjoint, sizeof(disjoint))) return false;
        for (uint32_t i = 0; i < m_Slots.size(); ++i)
            if (!SlotReady(i)) return false;
        return true;
    }

    bool D3D11Query::GetData(void* outData, size_t dataSize)
    {
        if (!outData || !IsReady()) return false;

        const size_t count = m_Slots.size();
        if (dataSize < (count + 1) * sizeof(uint64_t)) return false;
        if (m_Forgotten) { std::memset(outData, 0, (count + 1) * sizeof(uint64_t)); return true; }
        D3D11_QUERY_DATA_TIMESTAMP_DISJOINT disjoint;
        if (!Done(m_Context, m_Disjoint.Get(), &disjoint, sizeof(disjoint))) return false;

        uint64_t* out = static_cast<uint64_t*>(outData);
        out[0] = disjoint.Disjoint ? 0 : disjoint.Frequency;
        for (size_t i = 0; i < count; ++i)
        {
            UINT64 ticks = 0;
            if (m_Issued[i] && !Done(m_Context, m_Slots[i].Get(), &ticks, sizeof(ticks))) return false;
            out[1 + i] = m_Issued[i] ? ticks : 0;
        }
        return true;
    }
}
