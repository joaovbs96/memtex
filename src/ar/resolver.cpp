// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
// Ar URI resolver for the "memtex:" scheme (plugInfo: "uriSchemes": ["memtex"]).
// It sits next to the primary resolver: Ar dispatches every "memtex:" path here
// and everything else to the primary (default) resolver.
//
// "memtex:/name" resolves to itself while the name is published: a stable string
// across versions, which is what Hydra keys texture objects and reloads by.
// "memtex:/name?v=7" pins a version that is still alive.

#include "memtex/usd/asset.h"

#include <pxr/usd/ar/defineResolver.h>
#include <pxr/usd/ar/resolver.h>
#include <pxr/usd/ar/assetInfo.h>
#include <pxr/usd/ar/timestamp.h>
#include <pxr/base/tf/debug.h>
#include <pxr/base/tf/pathUtils.h>
#include <pxr/base/tf/stringUtils.h>

PXR_NAMESPACE_OPEN_SCOPE

// TF_DEBUG=MEMTEX_AR: prints the id of the registry this resolver reads (see
// Registry::id, memtex.registry_id()) and every resolve.
TF_DEBUG_CODES(MEMTEX_AR);

TF_REGISTRY_FUNCTION(TfDebug)
{
    TF_DEBUG_ENVIRONMENT_SYMBOL(MEMTEX_AR, "memtex Ar resolver: the registry in use and every resolve");
}

class ArMemtexResolver final : public ArResolver {
public:
    ArMemtexResolver()
    {
        TF_DEBUG(MEMTEX_AR).Msg("memtex: resolver created, global registry id %016llx\n",
                                static_cast<unsigned long long>(memtex::usd::ResolverRegistry().id()));
    }

protected:
    std::string _CreateIdentifier(const std::string &assetPath, const ArResolvedPath &) const override
    {
        // URIs are absolute: the anchor never applies. Re-emit the
        // canonical "memtex:/name" (the scheme is matched case-insensitively).
        auto parsed = memtex::ParseUri(assetPath);
        return parsed ? memtex::MakeUri(parsed->name, parsed->version) : assetPath;
    }

    std::string _CreateIdentifierForNewAsset(const std::string &assetPath, const ArResolvedPath &anchor) const override
    {
        return _CreateIdentifier(assetPath, anchor);
    }

    ArResolvedPath _Resolve(const std::string &assetPath) const override
    {
        auto parsed = memtex::ParseUri(assetPath);
        if (!parsed) return {};
        memtex::Registry &registry = memtex::usd::ResolverRegistry();
        memtex::TexturePtr texture =
            parsed->version ? registry.find(parsed->name, parsed->version) : registry.find(parsed->name);
        TF_DEBUG(MEMTEX_AR).Msg("memtex: resolve \"%s\" in registry %016llx: %s\n", assetPath.c_str(),
                                static_cast<unsigned long long>(registry.id()),
                                texture ? "found" : "not found");
        if (!texture) return {};
        return ArResolvedPath(memtex::MakeUri(parsed->name, parsed->version));
    }

    ArResolvedPath _ResolveForNewAsset(const std::string &) const override { return {}; }

    std::string _GetExtension(const std::string &assetPath) const override
    {
        // Readers choose a plugin by extension: raw memory always goes to the
        // memtex Hio plugin, whatever the name ends with; encoded bytes keep
        // their format's extension. The version query never counts.
        auto parsed = memtex::ParseUri(assetPath);
        if (!parsed) return TfGetExtension(assetPath);
        if (auto texture = Find(*parsed)) return memtex::ReaderExtension(*texture);
        return TfGetExtension(parsed->name);
    }

    ArAssetInfo _GetAssetInfo(const std::string &assetPath, const ArResolvedPath &resolvedPath) const override
    {
        ArAssetInfo info;
        auto parsed = memtex::ParseUri(resolvedPath.GetPathString());
        if (!parsed) return info;
        if (auto texture = Find(*parsed)) {
            info.version = std::to_string(texture->version());
            info.assetName = parsed->name;
        }
        return info;
    }

    ArTimestamp _GetModificationTimestamp(const std::string &, const ArResolvedPath &resolvedPath) const override
    {
        auto parsed = memtex::ParseUri(resolvedPath.GetPathString());
        if (!parsed) return {};
        auto texture = Find(*parsed);
        // Versions are below 2^53, so the double holds them exactly.
        return texture ? ArTimestamp(static_cast<double>(texture->version())) : ArTimestamp();
    }

    std::shared_ptr<ArAsset> _OpenAsset(const ArResolvedPath &resolvedPath) const override
    {
        auto parsed = memtex::ParseUri(resolvedPath.GetPathString());
        if (!parsed) return nullptr;
        auto texture = Find(*parsed);
        if (!texture) return nullptr;
        return std::make_shared<memtex::usd::Asset>(std::move(texture));
    }

    std::shared_ptr<ArWritableAsset> _OpenAssetForWrite(const ArResolvedPath &, WriteMode) const override
    {
        return nullptr;
    }

    bool _CanWriteAssetToPath(const ArResolvedPath &, std::string *whyNot) const override
    {
        if (whyNot) *whyNot = "memtex: assets are published through the memtex registry";
        return false;
    }

private:
    static memtex::TexturePtr Find(memtex::ParsedUri const &uri)
    {
        memtex::Registry &registry = memtex::usd::ResolverRegistry();
        return uri.version ? registry.find(uri.name, uri.version) : registry.find(uri.name);
    }
};

AR_DEFINE_RESOLVER(ArMemtexResolver, ArResolver);

PXR_NAMESPACE_CLOSE_SCOPE
