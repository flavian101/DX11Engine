#include "dxpch.h"
#include "ModelLoaderAdapter.h"
#include "ModelAsset.h"
#include "ModelImportSettings.h"

namespace DXEngine
{
    ModelImporter::LoadFunction MakeModelLoaderFunction(std::function<std::shared_ptr<RHI::IGraphicsDevice>()> deviceProvider,
                                                        std::shared_ptr<ModelLoader::Shared> shared)
    {
        auto loader = std::make_shared<std::unique_ptr<ModelLoader>>();      // shared by the copies of the returned function
        return [loader, deviceProvider, shared](const std::string& path, bool reload, std::string& error) -> std::shared_ptr<ModelAsset>
        {
            try
            {
                if (!*loader)
                {
                    std::shared_ptr<RHI::IGraphicsDevice> device = deviceProvider ? deviceProvider() : nullptr;
                    if (!device)
                    {
                        error = "there is no graphics device";
                        return nullptr;
                    }
                    *loader = std::make_unique<ModelLoader>(device, shared);
                }
                std::vector<std::string> problems;                      // the model's own import settings, kept next to it
                const ModelImportSettings settings = ModelImportSettings::LoadFor(path, &problems);
                if (reload)                                             // a reimport must read the file again
                {
                    (*loader)->ClearCache();
                    (*loader)->Forget(path, settings.ToLoadOptions());
                }
                for (std::string& p : problems) p = "import settings ('" + ModelImportSettings::FileFor(path) + "'): " + p;
                std::shared_ptr<ModelAsset> asset = (*loader)->LoadModel(path, settings.ToLoadOptions(), problems);
                if (!asset) error = (*loader)->GetLastError();
                return asset;
            }
            catch (const std::exception& e)                             // out of memory, a name Windows cannot spell: this import fails, no more
            {
                error = e.what();
                return nullptr;
            }
        };
    }
}
