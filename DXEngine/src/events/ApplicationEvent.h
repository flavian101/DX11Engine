#pragma once

#include "Event.h"
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace DXEngine {

	class  WindowResizeEvent : public Event
	{
	public:
		WindowResizeEvent(unsigned int width, unsigned int height)
			: m_width(width), m_height(height)
		{
		}
		inline unsigned int GetWidth() const { return m_width; }
		inline unsigned int GetHeight() const { return m_height; }

		std::string ToString() const override
		{
			std::stringstream ss;
			ss << "WindowResizeEvent: " << m_width << ", " << m_height;
			return ss.str();
		}
		EVENT_CLASS_TYPE(WindowResize)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)


	private:
		unsigned int m_width = NULL, m_height = NULL;
	};

	class  WindowCloseEvent : public Event
	{
	public:
		WindowCloseEvent() = default;
		std::string ToString() const override
		{
			return "WindowCloseEvent";
		}
		EVENT_CLASS_TYPE(WindowClose)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)
	};

	// Files and folders from the Explorer were let go over the window (Window::AcceptFiles). Paths are UTF-8; where: in the client area's pixels.
	class  FilesDroppedEvent : public Event
	{
	public:
		FilesDroppedEvent(std::vector<std::string> paths, int x, int y) : m_Paths(std::move(paths)), m_X(x), m_Y(y) {}
		const std::vector<std::string>& GetPaths() const { return m_Paths; }
		int GetX() const { return m_X; }
		int GetY() const { return m_Y; }
		std::string ToString() const override { return "FilesDroppedEvent: " + std::to_string(m_Paths.size()); }

		EVENT_CLASS_TYPE(FilesDropped)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)

	private:
		std::vector<std::string> m_Paths;
		int m_X = 0, m_Y = 0;
	};

	class  WindowFocusEvent : public Event
	{
	public:
		WindowFocusEvent() {}
		std::string ToString() const override
		{
			return "WindowFocusEvent";
		}

		EVENT_CLASS_TYPE(WindowFocus)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)
	};
	class  WindowLostFocusEvent : public Event
	{
	public:
		WindowLostFocusEvent() = default;

		std::string ToString() const override
		{
			return "WindowLostFocusEvent";
		}
		EVENT_CLASS_TYPE(WindowLostFocus)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)
	};
	class  AppTickEvent : public Event
	{
	public:
		AppTickEvent() {}
		std::string ToString() const override
		{
			return "AppTickEvent";
		}
		EVENT_CLASS_TYPE(AppTick)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)
	};

	class AppUpdateEvent : public Event
	{
	public:
		AppUpdateEvent() {}
		std::string ToString() const override
		{
			return "AppUpdateEvent";
		}
		EVENT_CLASS_TYPE(AppUpdate)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)

	};

	class AppRenderEvent : public Event
	{
	public:
		AppRenderEvent() {}
		std::string ToString() const override
		{
			return "AppRenderEvent";
		}
		EVENT_CLASS_TYPE(AppRender)
			EVENT_CLASS_CATEGORY(EventCategoryApplication)
	};
}