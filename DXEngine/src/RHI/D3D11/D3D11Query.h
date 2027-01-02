#pragma once
#include "RHI/GraphicsDevice.h"
#include <d3d11.h>
#include <wrl/client.h>
#include <vector>
#include "D3D11Object.h"

namespace DXEngine::RHI
{
    using Microsoft::WRL::ComPtr;

    // ==================================================================
    // D3D11Query: IQuery on top of ID3D11Query. 'count' slots, one ID3D11Query each.
    //
    // It also owns the TIMESTAMP_DISJOINT query D3D11 needs around timestamps: Begin opens it, End closes it, WriteTimestamp(slot) is an
    // End() on that slot's query. Slots that were not written since the last Begin are not waited for (their query was never issued and
    // would never be ready) and read back as 0.
    // ==================================================================
    class D3D11Query final : public IQuery, public D3D11Object
    {
    public:
        D3D11Query(ID3D11Device* device, ID3D11DeviceContext* context, const QueryDesc& desc);

        // IGraphicsResource
        const std::string& GetDebugName() const override { return m_DebugName; }
        void SetDebugName(const std::string& name) override { m_DebugName = name; }
        bool IsValid() const override { return m_Valid; }

        // D3D11Object. What was asked of the old device is answered with zeros (a timestamp frequency of 0: nothing known), so nobody
        // waits for an answer that never comes.
        void Drop() override;
        bool Make(ID3D11Device* device) override;

        // IQuery
        bool GetData(void* outData, size_t dataSize) override;
        bool IsReady() const override;

        // recording (called by D3D11CommandBuffer)
        void Begin();
        void End();
        void WriteTimestamp(uint32_t slot);

    private:
        bool SlotReady(uint32_t slot) const;

        ID3D11DeviceContext*             m_Context = nullptr;    // the immediate context (outlives every query); null: nothing is there
        std::vector<ComPtr<ID3D11Query>> m_Slots;
        std::vector<bool>                m_Issued;               // slot was ended since the last Begin
        ComPtr<ID3D11Query>              m_Disjoint;             // the interval the timestamps are written in
        bool                             m_DisjointIssued = false;
        bool                             m_Forgotten = false;    // made again since the last Begin
        bool                             m_Valid = false;
        std::string                      m_DebugName;
    };
}
