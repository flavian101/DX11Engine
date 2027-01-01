#pragma once
#include <d3d11.h>

namespace DXEngine::RHI
{
	// What D3D11Device made and can make again on another device, when the one it was made on is lost (D3D11Device::Renew). The object stays
	// the same, only what it holds of D3D11 is new, so nobody who points at it is left with something dead.
	class D3D11Object
	{
	public:
		virtual ~D3D11Object() = default;

		virtual void Drop() = 0;                          // lets go of everything that belongs to the old device
		virtual bool Make(ID3D11Device* device) = 0;      // after Drop. False: this device could not

		// Whether something failed on 'device' because it is lost. Then it is no failure: the object is made by Renew.
		static bool Gone(ID3D11Device* device) { return device && device->GetDeviceRemovedReason() != S_OK; }
	};
}
