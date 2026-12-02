#pragma once
#define NOMINMAX 

#include <wrl.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <DirectXMath.h>
#include "platform/windows/resource.h"
#include <Windows.h>
#include <unordered_map>
#include <memory>
#include <vector>
#include <functional>
#include <optional>
#include <iostream>
#include <sstream>
#include <algorithm>





#pragma comment(lib,"d3d11.lib")
#pragma comment(lib,"D3DCompiler.lib")
#pragma comment (lib, "dxguid.lib")