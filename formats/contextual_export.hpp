#include "formats/studio_model.hpp"
#pragma once
#include "formats/shader.hpp"
#include "formats/structured.hpp"
namespace rsr
{
inline ExportResult export_contextual_rpak(std::span<const Package> loaded, const Package &package, const Asset &asset,
                                           bool raw = false)
{
    if (!raw && asset.type == "mdl_")
        return export_studio_model(loaded, package, asset);
    if (!raw && (asset.type == "shdr" || asset.type == "shds"))
        return export_shader(loaded, package, asset);
    if (!raw && structured_type(asset.type))
        return export_structured(loaded, package, asset);
    return export_rpak(package, asset, raw);
}
inline void refresh_contextual_eligibility(std::span<Package> loaded)
{
    refresh_shader_eligibility(loaded);
    for (auto &package : loaded)
        if (package.format == "rpak")
            for (auto &asset : package.assets)
                if (structured_type(asset.type) && (!asset.native_export || asset.contextual_native_export))
                {
                    try
                    {
                        auto preview = preview_structured(std::span<const Package>(loaded), package, asset);
                        asset.name = preview.name;
                        asset.native_export = true;
                        asset.contextual_native_export = true;
                        asset.blocker.clear();
                    }
                    catch (const std::exception &error)
                    {
                        asset.native_export = false;
                        asset.contextual_native_export = false;
                        asset.blocker = error.what();
                    }
                }
}
}
