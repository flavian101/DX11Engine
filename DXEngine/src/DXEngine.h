#pragma once
#include "app/Application.h"
#include "renderer/ShaderCache.h"
#include "scene/Ray.h"
#include "assets/model/ModelAsset.h"
#include "assets/model/ModelLoader.h"
#include "resources/mesh/Mesh.h"
#include "camera/Camera.h"
#include "camera/FlyCameraController.h"
#include "events/MouseEvent.h"
#include "events/ApplicationEvent.h"
#include "events/KeyEvent.h"

#include "app/LayerStack.h"
#include <app/FrameTime.h>
#include "input/Input.h"

#include "renderer/Renderer.h"

// scene
#include "scene/Scene.h"
#include "scene/SceneFactory.h"
#include "scene/terrain/Heightfield.h"
#include "scene/terrain/TerrainEditing.h"
#include "scene/ScenePicking.h"
#include "scene/AnimationSystem.h"
#include "scene/ParticleSystem.h"
#include "scene/TransformSystem.h"
#include "scene/GameRuntime.h"
#include "scene/SceneSnapshot.h"
#include "assets/ProjectRoot.h"


#define DX_BIND_EVENT_FN(fn) std::bind(&fn, this, std::placeholders::_1)


