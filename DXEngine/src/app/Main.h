#pragma once
#include "DXEngine.h"
#include <filesystem>
#include <vector>

// Null: there is nothing to run (the editor started another program instead), and the program ends.
extern DXEngine::Application* DXEngine::CreateApplication();

// Laptops with two GPUs: ask the NVIDIA and AMD drivers for the fast one. They look for these names exported from the EXE itself (this
// header is part of each executable). The device also picks the high-performance adapter itself (D3D11Device::PickAdapter).
extern "C"
{
    __declspec(dllexport) unsigned long NvOptimusEnablement = 1;
    __declspec(dllexport) int AmdPowerXpressRequestHighPerformance = 1;
}

// The engine's files are found from the engine root (the folder that has assets/shaders, see EngineRoot), not from wherever it was
// started: look from the executable's folder, then from the working directory, and make the root the working directory (a
// game's folder is also its project; the editor enters its project afterwards, in CreateApplication).
// Nothing found leaves the working directory alone (the shader loader then says what it cannot find).
static void EnterEngineRoot()
{
    std::vector<std::filesystem::path> starts;
    wchar_t exe[MAX_PATH];
    const DWORD length = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (length > 0 && length < MAX_PATH) starts.push_back(std::filesystem::path(exe).parent_path());
    starts.push_back(std::filesystem::current_path());
    DXEngine::EngineRoot::Enter(starts);
}

int main(int argc, char** argv)
{
    try
    {
        EnterEngineRoot();
        auto application = DXEngine::CreateApplication();
        if (!application) return 0;
        int result = application->createLoop();
        delete application;
        return result;
    }
    catch (const std::exception& e)
    {
        MessageBoxA(nullptr, e.what(), "Somnium Engine", MB_OK | MB_ICONERROR);
        return -1;
    }
}
