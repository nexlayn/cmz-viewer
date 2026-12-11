// High-level asset loader: opens an .xnb file, decompresses it, parses the
// content graph, and resolves shared resources + external references into a
// ready-to-render ParsedAsset.
#pragma once

#include <string>

#include "parsing/XnbTypes.h"

namespace cmz {

// Loads and fully parses one asset. `assetName` is used for diagnostics and
// as the base for resolving external references (relative paths).
// Throws XnbException on any structural failure.
ParsedAsset loadAsset(const std::string& path, const std::string& assetName = {});

// Recursively loads an asset plus all assets it references (external
// references such as DNAEffect -> Effect/Texture). `visited` tracks already
// loaded assets to avoid cycles / double loads. Returns assets in dependency
// order (referenced assets first).
std::vector<ParsedAsset> loadAssetTree(const std::string& path, const std::string& assetName = {});

// Lists the type-reader names present in an asset's type table without
// parsing the object graph (useful for auditing which readers exist).
std::vector<std::string> listTypeReaders(const std::string& path);

// Structural integrity checks (buffer ranges, mip sizes, declaration bounds).
// Returns an empty vector when the asset is internally consistent.
std::vector<std::string> verifyAsset(const ParsedAsset& asset);

}  // namespace cmz