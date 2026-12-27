// What a game has over its finished picture (ScreenPass): rectangles, each a plain colour, a part of a picture, or a letter.
// Display colours in, display colours out.

struct ScreenQuad {                      // mirrors ScreenQuad in ui/ScreenDrawList.h
    float4 rect;                         // pixels: left, top, right, bottom
    float4 uv;                           // 0..1 (a letter: pixels of its atlas)
    float4 colour;
    float4 edge;                         // a letter: the outline's colour, and how thick in pixels. Otherwise: the whole rect, for the corners
    float  kind;                         // 0 a plain colour, 1 a picture, 2 a letter
    float  a;                            // a letter: pixels of the screen to one of the atlas. Otherwise: the corners' radius
    float  b;                            // a letter: how soft its edge is, in pixels
    float  unused;
};
StructuredBuffer<ScreenQuad> ScreenQuads : register(t69);

cbuffer ScreenData : register(b6)        // ScreenConstants
{
    float2 viewSize;                     // pixels
    float2 atlasSize;                    // of the letters drawn, pixels
    uint   firstQuad;
    float3 screenPadding;
};

struct ScreenVsOut {
    float4 position : SV_POSITION;
    float2 at : TEXCOORD0;               // pixels
    float2 uv : TEXCOORD1;
    nointerpolation uint quad : TEXCOORD2;
};
