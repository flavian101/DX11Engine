#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <assimp/scene.h>
#include "resources/material/MaterialSlots.h"   // TextureColorSpace
#include "resources/texture/PreparedImage.h"
#include <functional>
#include <vector>

namespace DXEngine
{
	namespace RHI { class IGraphicsDevice; class ITexture; }

	// Loads the textures a model refers to (files, embedded images) as RHI textures,
	// with a per-path cache and neutral fallbacks for missing files.
	class TextureLoader
	{
	public:
		explicit TextureLoader(std::shared_ptr<RHI::IGraphicsDevice> device);

		// colorSpace: how the image is meant to be read (sRGB for colours, linear for data); the importer takes it from the
		// slot table. It is part of the cache key: one file can be an albedo in one material and data in another, and the two
		// must not share a texture.
		std::shared_ptr<RHI::ITexture> LoadTexture(const std::string& filepath, aiTextureType type, TextureColorSpace colorSpace);
		std::shared_ptr<RHI::ITexture> LoadEmbeddedTexture(const aiScene* scene, const std::string& filepath, TextureColorSpace colorSpace);

		// The scene whose embedded textures ("*0", "*1", ...) LoadTexture should resolve. ModelLoader sets it
		// while it processes a scene and clears it afterwards; it is never owned or kept.
		void SetCurrentScene(const aiScene* scene) { m_CurrentScene = scene; }

		// The largest side a texture keeps (a larger one is halved until it fits; 0 = no limit): the import setting. Part of the cache key.
		void SetMaxSize(uint32_t maxSize) { m_MaxSize = maxSize; }


		// ---- loading a model's textures side by side
		// While recording, LoadTexture only notes which file is wanted, in which colour space, and returns null: a dry run of the
		// materials gives the list. Prefetch then makes them ready at once (cached copies read, or files decoded and mipped, on the
		// job system's threads) and uploads them on this thread; the real LoadTexture calls find them loaded. The prefetched
		// textures are held until ReleasePrefetched (the cache itself keeps only weak references). Embedded images are not prefetched.
		struct Request { std::string path; TextureColorSpace colorSpace = TextureColorSpace::Linear; };
		void BeginRecording();
		std::vector<Request> EndRecording();
		// 'label' names the load in LoadProgress reports ("loading the textures of ship.gltf"). Returns how many were loaded.
		size_t Prefetch(const std::vector<Request>& requests, const std::string& label = {});
		void ReleasePrefetched() { m_Held.clear(); }

		// Texture type utilities
		std::string GetTextureTypeName(aiTextureType type) const;
		// Decided from the FILE NAME (an RHI texture does not remember where it came from).
		bool IsHeightMap(const std::string& filepath) const;

		// Cache management
		void EnableCaching(bool enable) { m_CachingEnabled = enable; }
		void ClearCache() { m_TextureCache.clear(); }
		size_t GetCacheSize() const { return m_TextureCache.size(); }

		// Statistics
		size_t GetTexturesLoaded() const { return m_TexturesLoaded; }
		void ResetStats() { m_TexturesLoaded = 0; }

	private:
		std::string CacheKey(const std::string& filepath, TextureColorSpace colorSpace) const;
		static PreparedImage Prepare(const std::string& filepath, TextureColorSpace colorSpace, uint32_t maxSize);   // any thread
		std::shared_ptr<RHI::ITexture> Upload(const std::string& cacheKey, const std::string& filepath, PreparedImage& image);

		std::shared_ptr<RHI::IGraphicsDevice> m_Device;
		bool                                         m_Recording = false;
		std::vector<Request>                         m_Recorded;
		std::vector<std::shared_ptr<RHI::ITexture>>  m_Held;
		std::unordered_map<std::string, std::weak_ptr<RHI::ITexture>> m_TextureCache;
		const aiScene* m_CurrentScene = nullptr;
		bool   m_CachingEnabled = true;
		size_t m_TexturesLoaded = 0;
		uint32_t m_MaxSize = 0;
	};
}
