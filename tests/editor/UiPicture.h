#pragma once
// ImGui frames without a window or a GPU, and a picture (PPM) of what one drew, by a small rasteriser: for looking at a panel.
#include "imgui.h"
#include "imgui_internal.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <string>
#include <vector>

#ifndef UI_PICTURE_ONLY                       // (a test that has its own)
inline void ServiceTextures()
{
    for (ImTextureData* tex : ImGui::GetPlatformIO().Textures)
    {
        if (tex->Status == ImTextureStatus_WantCreate) { tex->SetTexID(static_cast<ImTextureID>(1)); tex->SetStatus(ImTextureStatus_OK); }
        else if (tex->Status == ImTextureStatus_WantUpdates) tex->SetStatus(ImTextureStatus_OK);
        else if (tex->Status == ImTextureStatus_WantDestroy) tex->SetStatus(ImTextureStatus_Destroyed);
    }
}
#endif

// ------------------------------------------------------------------ a picture of what ImGui drew
inline void Picture(const std::string& path)
{
    const ImDrawData* data = ImGui::GetDrawData();
    const int w = static_cast<int>(data->DisplaySize.x), h = static_cast<int>(data->DisplaySize.y);
    std::vector<float> image(static_cast<size_t>(w) * h * 3, 0.10f);
    ImTextureData* font = ImGui::GetPlatformIO().Textures.Size ? ImGui::GetPlatformIO().Textures[0] : nullptr;
    for (const ImDrawList* list : data->CmdLists)
        for (const ImDrawCmd& cmd : list->CmdBuffer)
        {
            if (cmd.UserCallback) continue;
            for (unsigned int i = 0; i + 2 < cmd.ElemCount; i += 3)
            {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; ++k) v[k] = &list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i + k]];
                const float area = (v[1]->pos.x - v[0]->pos.x) * (v[2]->pos.y - v[0]->pos.y) - (v[2]->pos.x - v[0]->pos.x) * (v[1]->pos.y - v[0]->pos.y);
                if (area == 0.0f) continue;
                const int x0 = static_cast<int>(std::max({ 0.0f, cmd.ClipRect.x, std::floor(std::min({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x })) }));
                const int y0 = static_cast<int>(std::max({ 0.0f, cmd.ClipRect.y, std::floor(std::min({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y })) }));
                const int x1 = static_cast<int>(std::min({ static_cast<float>(w), cmd.ClipRect.z, std::ceil(std::max({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x })) }));
                const int y1 = static_cast<int>(std::min({ static_cast<float>(h), cmd.ClipRect.w, std::ceil(std::max({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y })) }));
                for (int y = y0; y < y1; ++y)
                    for (int x = x0; x < x1; ++x)
                    {
                        const float px = x + 0.5f, py = y + 0.5f;
                        const auto edge = [&](const ImDrawVert* a, const ImDrawVert* b) { return ((b->pos.x - a->pos.x) * (py - a->pos.y) - (b->pos.y - a->pos.y) * (px - a->pos.x)) / area; };
                        const float b0 = edge(v[1], v[2]), b1 = edge(v[2], v[0]), b2 = edge(v[0], v[1]);
                        if (b0 < 0 || b1 < 0 || b2 < 0 || (b0 == 0 && b1 == 0) ) continue;
                        float c[4] = {};
                        for (int k = 0; k < 4; ++k)
                            for (int n = 0; n < 3; ++n) c[k] += (n == 0 ? b0 : n == 1 ? b1 : b2) * ((v[n]->col >> (k * 8)) & 255) / 255.0f;
                        if (font && font->Pixels)
                        {
                            const float u = (b0 * v[0]->uv.x + b1 * v[1]->uv.x + b2 * v[2]->uv.x) * font->Width - 0.5f, t = (b0 * v[0]->uv.y + b1 * v[1]->uv.y + b2 * v[2]->uv.y) * font->Height - 0.5f;
                            const int tx = std::clamp(static_cast<int>(std::lround(u)), 0, font->Width - 1), ty = std::clamp(static_cast<int>(std::lround(t)), 0, font->Height - 1);
                            const unsigned char* p = static_cast<const unsigned char*>(font->GetPixelsAt(tx, ty));
                            c[3] *= (font->BytesPerPixel == 4 ? p[3] : p[0]) / 255.0f;
                        }
                        for (int k = 0; k < 3; ++k) { float& out = image[(static_cast<size_t>(y) * w + x) * 3 + k]; out = out * (1 - c[3]) + c[k] * c[3]; }
                    }
            }
        }
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << w << " " << h << "\n255\n";
    for (const float f : image) file.put(static_cast<char>(static_cast<unsigned char>(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f)));
}
