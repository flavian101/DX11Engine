#pragma once
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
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
		// The textures loaded from files, while they live (by CacheKey). Loaders on several threads share one, so a texture two models
		// use is one texture whoever read them, and a reimport makes all of them read their files again. One that is being made right now
		// ('making') is waited for by the others.
		struct Loaded
		{
			std::mutex mutex;
			std::condition_variable changed;
			std::unordered_map<std::string, std::weak_ptr<RHI::ITexture>> textures;
			std::unordered_set<std::string> making;
			uint64_t generation = 0;                 // counts the ClearCache calls: what was read before one may be an old file, and is not shared after it
		};
		explicit TextureLoader(std::shared_ptr<RHI::IGraphicsDevice> device, std::shared_ptr<Loaded> shared = nullptr);

		// colorSpace: how the image is meant to be read (sRGB for colours, linear for data); the importer takes it from the
		// slot table. It is part of the cache key: one file can be an albedo in one material and data in another, and the two
		// must not share a texture.
		std::shared_ptr<RHI::ITexture> LoadTexture(const std::string& filepath, aiTextureType type, TextureColorSpace colorSpace);

		// The scene whose embedded textures ("*0", "*1", ...) LoadTexture should resolve. ModelLoader sets it
		// while it processes a scene and clears it afterwards; it is never owned or kept.
		void SetCurrentScene(const aiScene* scene) { m_CurrentScene = scene; }
		// Another model starts: the pictures inside the last one are forgotten (their names mean something else now).
		void StartModel() { m_Held.clear(); m_Embedded.clear(); m_CookedFiles.clear(); }

		// The largest side a texture keeps (a larger one is halved until it fits; 0 = no limit): the import setting. Part of the cache key.
		void SetMaxSize(uint32_t maxSize) { m_MaxSize = maxSize; }


		// ---- loading a model's textures side by side
		// While recording, LoadTexture only notes which file is wanted, in which colour space, and returns null: a dry run of the
		// materials gives the list. Prefetch then makes them ready at once (cached copies read, or files decoded and mipped, on the
		// job system's threads) and uploads them on this thread; the real LoadTexture calls find them loaded. The prefetched
		// textures are held until ReleasePrefetched (the cache itself keeps only weak references). A picture inside the model ("*0") is
		// loaded the same way. A load that is to stop (LoadProgress::Stopping) returns early with what it has.
		struct Request
		{
			std::string path;
			TextureColorSpace colorSpace = TextureColorSpace::Linear;
			std::string cooked;                      // a picture inside a model that was cooked before (ModelCache): its cooked copy, which is all there is
		};
		void BeginRecording();
		std::vector<Request> EndRecording();
		// 'label' names the load in LoadProgress reports ("loading the textures of ship.gltf"). Returns how many were loaded.
		size_t Prefetch(const std::vector<Request>& requests, const std::string& label = {});
		void ReleasePrefetched() { m_Held.clear(); }

		// For ModelCache. A texture of the last loaded scene that came from inside it: its cooked copy's file ("" otherwise, or when the
		// texture cache is off). And the way back: that texture from its cooked copy alone (prefetched or read now; null when it is gone).
		std::string CookedFileOf(const RHI::ITexture* texture) const;
		std::shared_ptr<RHI::ITexture> LoadCooked(const std::string& name, const std::string& cookedFile, TextureColorSpace colorSpace);

		// Texture type utilities
		std::string GetTextureTypeName(aiTextureType type) const;
		// Decided from the FILE NAME (an RHI texture does not remember where it came from).
		bool IsHeightMap(const std::string& filepath) const;

		// Cache management
		void EnableCaching(bool enable) { m_CachingEnabled = enable; }
		void ClearCache() { std::lock_guard<std::mutex> lock(m_Files->mutex); m_Files->textures.clear(); ++m_Files->generation; }

		// Statistics
		size_t GetTexturesLoaded() const { return m_TexturesLoaded; }
		void ResetStats() { m_TexturesLoaded = 0; }

	private:
		std::string CacheKey(const std::string& filepath, TextureColorSpace colorSpace) const;
		static PreparedImage Prepare(const std::string& filepath, TextureColorSpace colorSpace, uint32_t maxSize);   // any thread
		static PreparedImage PrepareEmbedded(const aiScene* scene, const std::string& name, TextureColorSpace colorSpace, uint32_t maxSize);   // any thread
		static PreparedImage PrepareCooked(const std::string& name, const std::string& cookedFile, TextureColorSpace colorSpace);              // any thread
		// The loaded textures by CacheKey: the files' (they outlive a model), and the current model's own pictures ("*0" is another
		// image in every model).
		std::shared_ptr<RHI::ITexture> Known(const std::string& name, const std::string& cacheKey) const;      // null: not loaded (any more)
		// The texture to use from now on: this one, or the one another loader made of the same file meanwhile. 'generation': when its file was read.
		std::shared_ptr<RHI::ITexture> Keep(const std::string& name, const std::string& cacheKey, std::shared_ptr<RHI::ITexture> texture, uint64_t generation);
		std::shared_ptr<RHI::ITexture> Upload(const std::string& cacheKey, const std::string& filepath, PreparedImage& image, uint64_t generation);
		uint64_t Generation() const { std::lock_guard<std::mutex> lock(m_Files->mutex); return m_Files->generation; }
		struct Job { std::string key; Request request; PreparedImage image; };
		// Reads and uploads them; 'made' hears of each when it is over. 'done' of 'total' have been loaded before.
		size_t MakeSideBySide(std::vector<Job>& jobs, uint64_t generation, const std::function<void(const std::string& key)>& made, const std::string& label, size_t& done, size_t total);

		std::shared_ptr<RHI::IGraphicsDevice> m_Device;
		bool                                         m_Recording = false;
		std::vector<Request>                         m_Recorded;
		std::unordered_map<std::string, std::shared_ptr<RHI::ITexture>> m_Held;  // this load's, by CacheKey: it uses these, whatever the others do
		std::shared_ptr<Loaded> m_Files;
		std::unordered_map<std::string, std::weak_ptr<RHI::ITexture>> m_Embedded;
		std::unordered_map<const RHI::ITexture*, std::string> m_CookedFiles;     // of the pictures inside the last model
		const aiScene* m_CurrentScene = nullptr;
		bool   m_CachingEnabled = true;
		size_t m_TexturesLoaded = 0;
		uint32_t m_MaxSize = 0;
	};
}
