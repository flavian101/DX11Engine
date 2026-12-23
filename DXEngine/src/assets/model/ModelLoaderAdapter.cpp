#include "dxpch.h"
#include "ModelLoaderAdapter.h"
#include "ModelAsset.h"
#include "ModelLoader.h"
#include "ModelImportSettings.h"
#include <algorithm>

namespace DXEngine
{
    ModelImporter::LoadFunction MakeModelLoaderFunction(std::function<std::shared_ptr<RHI::IGraphicsDevice>()> deviceProvider)
    {
        auto loader = std::make_shared<std::unique_ptr<ModelLoader>>();      // shared by the copies of the returned function
        return [loader, deviceProvider](const std::string& path, bool reload, std::string& error) -> std::shared_ptr<ModelAsset>
        {
            if (!*loader)
            {
                std::shared_ptr<RHI::IGraphicsDevice> device = deviceProvider ? deviceProvider() : nullptr;
                if (!device)
                {
                    error = "there is no graphics device";
                    return nullptr;
                }
                *loader = std::make_unique<ModelLoader>(device);
            }
            std::vector<std::string> problems;                      // the model's own import settings, kept next to it
            const ModelImportSettings settings = ModelImportSettings::LoadFor(path, &problems);
            if (reload)                                             // a reimport must read the file again
            {
                (*loader)->ClearCache();
                (*loader)->Forget(path, settings.ToLoadOptions());
            }
            std::shared_ptr<ModelAsset> asset = (*loader)->LoadModel(path, settings.ToLoadOptions());
            if (!asset) { error = (*loader)->GetLastError(); return nullptr; }
            for (const std::string& p : problems)                   // once: a cached asset comes back here again
            {
                const std::string line = "import settings ('" + ModelImportSettings::FileFor(path) + "'): " + p;
                if (std::find(asset->warnings.begin(), asset->warnings.end(), line) == asset->warnings.end()) asset->warnings.push_back(line);
            }
            return asset;
        };
    }
}
