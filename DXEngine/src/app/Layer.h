#pragma once
#include "events/Event.h"
#include "FrameTime.h"

namespace DXEngine {
	class Layer
	{
	public:
		Layer(const std::string& name = "layer");
		virtual ~Layer();

		virtual void OnAttach(){}
		virtual void OnDetach(){}
		virtual void OnUpdate(float dt){}
		virtual void OnUIRender(){}
		virtual void OnEvent(Event& event){}
	protected:
		std::string mDX_DEBUGName;
	};
}

