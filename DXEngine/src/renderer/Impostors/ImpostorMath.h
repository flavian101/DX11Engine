#pragma once
#include <DirectXMath.h>
#include <cstdint>

namespace DXEngine
{
    // How an impostor's pictures are laid out: kSide x kSide views of a thing, taken from all over the upper half of a sphere around it
    // (nobody sees a tree from below the ground). The half sphere is folded open into a square (a hemi-octahedral map), so the views are
    // evenly spread, each is a square of the same size, and the ones nearest to any direction are neighbours.
    // assets/shaders/impostor.hlsli does the same sums on the GPU; the tests hold these against each other through the pictures.
    namespace ImpostorMath
    {
        constexpr uint32_t kSide = 10;                   // views along a side; the ones on the rim of the square look level
        constexpr uint32_t kFramePixels = 128;           // of one view
        constexpr uint32_t kOversample = 4;              // each is drawn this many times larger and averaged down
        constexpr uint32_t kMips = 6;                    // 128 .. 4 pixels a view: smaller ones would run into each other
        constexpr uint32_t kSheetPixels = kSide * kFramePixels;
        constexpr uint32_t kViews = kSide * kSide;
        constexpr float    kMargin = 1.04f;              // room around the thing in its picture, for filtering

        // A direction (from the thing to the viewer, unit length; one from below counts as level) to its place in the square, 0..1 each, and back.
        DirectX::XMFLOAT2 ToSquare(const DirectX::XMFLOAT3& direction);
        DirectX::XMFLOAT3 FromSquare(const DirectX::XMFLOAT2& square);
        // The direction view 'column', 'row' was taken from.
        DirectX::XMFLOAT3 ViewDirection(uint32_t column, uint32_t row);

        // The three views around a direction and how much each counts (they add up to 1).
        inline constexpr float kLeastShare = 0.12f;      // (as in Impostor.vs.hlsl)
        struct Blend { uint32_t column[3]{}, row[3]{}; float weight[3]{}; };
        Blend Around(const DirectX::XMFLOAT3& direction);

        // What stands in the pictures: an upright cylinder.
        struct Shape
        {
            DirectX::XMFLOAT3 centre{ 0, 0, 0 };
            float radius = 0.0f, halfHeight = 0.0f;
            // Half the width and height of what a view from 'direction' shows, margin included.
            DirectX::XMFLOAT2 Extent(const DirectX::XMFLOAT3& direction) const;
            float Largest() const;                       // of all of them
            float Reach() const;                         // how far from the middle anything is
        };

        // The two axes of a view's picture, in the thing's space.
        void Axes(const DirectX::XMFLOAT3& direction, DirectX::XMFLOAT3& right, DirectX::XMFLOAT3& up);
        // The thing's space -> the clip space of its view (nothing perspective; z from 0, nearest, to 1).
        DirectX::XMFLOAT4X4 ViewMatrix(const Shape& shape, const DirectX::XMFLOAT3& direction);
    }
}
