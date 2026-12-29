#pragma once
#include "MaterialTypes.h"
#include "scene/terrain/TerrainLayers.h"
#include <DirectXMath.h>
#include <cstddef>
#include <memory>


namespace DXEngine
{

	// A terrain layer's flat colour, and in w its roughness, before anyone chose another (TerrainLayers.h).
	inline DirectX::XMFLOAT4 DefaultTerrainColor(uint32_t layer)
	{
		const TerrainLayers::LayerDefault& d = TerrainLayers::Default(layer);
		return { d.r, d.g, d.b, TerrainLayer::kUsualRoughness };
	}

	struct MaterialProperties
	{
		DirectX::XMFLOAT4 diffuseColor = { 1.0f,1.0f,1.0f,1.0f };
		DirectX::XMFLOAT4 specularColor = { 1.0f,1.0f,1.0f,1.0f };
		DirectX::XMFLOAT4 emissiveColor = { 0.0f,0.0f,0.0f,1.0f };

		float shininess = 32.0f;
		float metallic = 0.0f;
		float roughness = 0.5f;
		float alpha = 1.0f;

		float normalScale = 1.0f;
		float heightScale = 0.05f;
		float occlusionStrength = 1.0f;
		float emissiveIntensity = 3.0f;

		//Texture tiling and offset
		DirectX::XMFLOAT2 textureScale = { 1.0f,1.0f };
		DirectX::XMFLOAT2 textureOffset = { 0.0f,0.0f };
		DirectX::XMFLOAT2 detailScale = { 8.0f, 8.0f };    
		DirectX::XMFLOAT2 detailOffset = { 0.0f, 0.0f };

		// Which channel of its image carries each data map: x = roughness, y = metallic, z = occlusion (0 R, 1 G, 2 B, 3 A),
		// w = 1 when the normal map is DirectX style (+Y down: its green channel is flipped), 0 for OpenGL style (the engine's own). Separate grey maps use R (the default); a glTF "metallicRoughness" image has roughness in G and metallic in B.
		DirectX::XMFLOAT4 dataChannels = { 0.0f, 0.0f, 0.0f, 0.0f };

		// The Terrain shading model only: how many METRES of ground one repeat of each texture layer covers (layers 0..3, then 4..7). A bigger
		// number is a bigger, less repeated texture. The other models ignore them.
		DirectX::XMFLOAT4 terrainTileA = { 4.0f, 4.0f, 4.0f, 4.0f };
		DirectX::XMFLOAT4 terrainTileB = { 4.0f, 4.0f, 4.0f, 4.0f };

		// The Terrain shading model only: per layer, xyz the flat colour (LINEAR) it shows with no colour image, w its roughness (0..1; a
		// roughness map in the layer arrays is multiplied by it).
		DirectX::XMFLOAT4 terrainColor[8] = {
			DefaultTerrainColor(0), DefaultTerrainColor(1), DefaultTerrainColor(2), DefaultTerrainColor(3),
			DefaultTerrainColor(4), DefaultTerrainColor(5), DefaultTerrainColor(6), DefaultTerrainColor(7) };

		// The Terrain shading model only: x how much the layers' height maps decide where one layer gives way to another (0 = the painted
		// weights alone, 1 = crisp edges along the heights), y the layers that have a colour image (bit i = layer i), z those that have any
		// surface image (normal, roughness or occlusion), w how many slices the layer arrays have. Written by TerrainLayerArrays::Bind.
		DirectX::XMFLOAT4 terrainLayers = { 0.5f, 0.0f, 0.0f, 0.0f };

		// Layers of the surface, for the lit models.
		float specularLevel = 1.0f;       // what a non-metal reflects head on: 1 = 4 % (nearly everything), 2 = 8 %, 0 = no reflection at all
		float clearCoat = 0.0f;           // a thin clear varnish over it (car paint, lacquered wood, wet stone), 0..1
		float clearCoatRoughness = 0.1f;
		float lightThrough = 0.0f;        // a thin thing (leaves, cloth, paper): how much light comes out on the other side, 1 = as much as it reflects
		DirectX::XMFLOAT4 throughColor = { 1.0f, 1.0f, 1.0f, 1.0f };      // rgb: tints that light, on top of the surface's own colour

		// Glass, for the Lit model (Material::IsGlass): what is behind it is seen through it, bent and blurred (behind.hlsli). What it reflects
		// stays specularLevel's.
		float transmission = 0.0f;        // how much of the light that is not reflected goes through instead of being scattered back: 0 solid, 1 clear glass
		float refraction = 1.5f;          // index of refraction: how much it bends (1 not at all, water 1.33, glass 1.5, diamond 2.4)
		float thickness = 0.0f;           // how thick the glass behind the surface is, in the mesh's own units: 0 = a thin pane or a hollow bulb, bends nothing
		float absorbDistance = 0.0f;      // after this many metres of it, white light has absorbColor; 0 = it absorbs nothing
		DirectX::XMFLOAT4 absorbColor = { 1.0f, 1.0f, 1.0f, 1.0f };

		// The packed data map (TextureSlot::Specular): which channel has x the occlusion, y the roughness, z the metallic (0 R, 1 G, 2 B, 3 A,
		// 4 = the image does not have it). w: which images hold SMOOTHNESS, 1 - roughness: 1 the roughness map, 2 the packed one, 3 both.
		// Default: ORM.
		DirectX::XMFLOAT4 packedChannels = { 0.0f, 1.0f, 2.0f, 0.0f };

		// Its pictures are a sheet of frames that play, read row by row from the top left: columns, rows, frames, frames a second (0 = a picture
		// like any other). A surface lies on ONE frame of the sheet; it begins with that one, so things on different frames are not in step.
		DirectX::XMFLOAT4 flipbook = { 1.0f, 1.0f, 1.0f, 0.0f };
	};

	// This struct IS the constant buffer b2: the bytes are uploaded as they are and read by `cbuffer MaterialBufferData` in
	// common.hlsli, field by field in this order. Nothing checks that automatically, so the layout is pinned here: an added,
	// removed or reordered field fails the build instead of corrupting every material on screen.
	static_assert(sizeof(MaterialProperties) == 400, "MaterialProperties must stay 400 bytes (25 x float4) to match cbuffer MaterialBufferData");
	static_assert(sizeof(MaterialProperties) % 16 == 0, "a constant buffer is a multiple of 16 bytes");
	static_assert(offsetof(MaterialProperties, specularColor)    == 16, "MaterialProperties layout changed (specularColor)");
	static_assert(offsetof(MaterialProperties, emissiveColor)    == 32, "MaterialProperties layout changed (emissiveColor)");
	static_assert(offsetof(MaterialProperties, shininess)        == 48, "MaterialProperties layout changed (shininess)");
	static_assert(offsetof(MaterialProperties, metallic)         == 52, "MaterialProperties layout changed (metallic)");
	static_assert(offsetof(MaterialProperties, roughness)        == 56, "MaterialProperties layout changed (roughness)");
	static_assert(offsetof(MaterialProperties, alpha)            == 60, "MaterialProperties layout changed (alpha)");
	static_assert(offsetof(MaterialProperties, normalScale)      == 64, "MaterialProperties layout changed (normalScale)");
	static_assert(offsetof(MaterialProperties, heightScale)      == 68, "MaterialProperties layout changed (heightScale)");
	static_assert(offsetof(MaterialProperties, occlusionStrength)== 72, "MaterialProperties layout changed (occlusionStrength)");
	static_assert(offsetof(MaterialProperties, emissiveIntensity)== 76, "MaterialProperties layout changed (emissiveIntensity)");
	static_assert(offsetof(MaterialProperties, textureScale)     == 80, "MaterialProperties layout changed (textureScale)");
	static_assert(offsetof(MaterialProperties, textureOffset)    == 88, "MaterialProperties layout changed (textureOffset)");
	static_assert(offsetof(MaterialProperties, detailScale)      == 96, "MaterialProperties layout changed (detailScale)");
	static_assert(offsetof(MaterialProperties, detailOffset)     == 104, "MaterialProperties layout changed (detailOffset)");
	static_assert(offsetof(MaterialProperties, dataChannels)     == 112, "MaterialProperties layout changed (dataChannels)");
	static_assert(offsetof(MaterialProperties, terrainTileA)     == 128, "MaterialProperties layout changed (terrainTileA)");
	static_assert(offsetof(MaterialProperties, terrainTileB)     == 144, "MaterialProperties layout changed (terrainTileB)");
	static_assert(offsetof(MaterialProperties, terrainColor)     == 160, "MaterialProperties layout changed (terrainColor)");
	static_assert(offsetof(MaterialProperties, terrainLayers)    == 288, "MaterialProperties layout changed (terrainLayers)");
	static_assert(offsetof(MaterialProperties, specularLevel)    == 304, "MaterialProperties layout changed (specularLevel)");
	static_assert(offsetof(MaterialProperties, throughColor)     == 320, "MaterialProperties layout changed (throughColor)");
	static_assert(offsetof(MaterialProperties, transmission)     == 336, "MaterialProperties layout changed (transmission)");
	static_assert(offsetof(MaterialProperties, absorbColor)      == 352, "MaterialProperties layout changed (absorbColor)");
	static_assert(offsetof(MaterialProperties, packedChannels)   == 368, "MaterialProperties layout changed (packedChannels)");
	static_assert(offsetof(MaterialProperties, flipbook)         == 384, "MaterialProperties layout changed (flipbook)");
}
