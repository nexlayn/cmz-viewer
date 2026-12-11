// High-level asset loader implementation.
#include "parsing/ModelLoader.h"

#include "parsing/XnbFile.h"
#include "parsing/XnbContentReader.h"

#include <filesystem>
#include <unordered_map>
#include <unordered_set>

namespace cmz {
namespace fs = std::filesystem;

namespace {

struct LoadContext {
    // Resolved absolute path -> parsed asset (shared so repeated references
    // are only parsed once).
    std::unordered_map<std::string, std::shared_ptr<ParsedAsset>> cache;
    // Assets currently being parsed (cycle detection).
    std::unordered_set<std::string> visiting;
    // Completed assets in dependency order (referenced assets first).
    std::vector<std::shared_ptr<ParsedAsset>> order;
};

std::string keyOf(const fs::path& p) { return fs::weakly_canonical(p).string(); }

// Loads one asset (and everything it references) into the context.
std::shared_ptr<ParsedAsset> loadRecursive(const fs::path& assetFile, LoadContext& ctx) {
    std::string key = keyOf(assetFile);

    auto it = ctx.cache.find(key);
    if (it != ctx.cache.end()) return it->second;

    // Cycle guard: a reference loop returns null rather than infinite recursion.
    if (ctx.visiting.count(key)) return nullptr;
    ctx.visiting.insert(key);

    std::shared_ptr<ParsedAsset> result;
    try {
        auto payload = loadXnbPayload(assetFile.string());
        fs::path baseDir = assetFile.parent_path();

        ContentReader reader(std::move(payload), assetFile.string(),
                             [&ctx, baseDir](const std::string& ref) -> std::shared_ptr<ParsedAsset> {
                                 if (ref.empty()) return nullptr;
                                 // XNA paths are Windows-style; normalize separators.
                                 std::string normalized = ref;
                                 for (char& c : normalized)
                                     if (c == '\\') c = '/';
                                 fs::path p = baseDir / normalized;
                                 if (!p.has_extension()) p += ".xnb";
                                 return loadRecursive(p, ctx);
                             });

        result = std::make_shared<ParsedAsset>(reader.readAsset());
    } catch (...) {
        ctx.visiting.erase(key);
        throw;
    }

    ctx.visiting.erase(key);
    ctx.cache[key] = result;
    ctx.order.push_back(result);
    return result;
}

}  // namespace

ParsedAsset loadAsset(const std::string& path, const std::string& assetName) {
    LoadContext ctx;
    fs::path p(path);
    auto asset = loadRecursive(p, ctx);
    if (!asset) throw XnbException("failed to load asset: " + path);
    ParsedAsset copy = *asset;
    if (!assetName.empty()) copy.assetName = assetName;
    return copy;
}

std::vector<ParsedAsset> loadAssetTree(const std::string& path, const std::string& assetName) {
    LoadContext ctx;
    fs::path p(path);
    loadRecursive(p, ctx);
    std::vector<ParsedAsset> out;
    out.reserve(ctx.order.size());
    for (auto& a : ctx.order) out.push_back(*a);
    if (!assetName.empty() && !out.empty()) out.front().assetName = assetName;
    return out;
}

std::vector<std::string> listTypeReaders(const std::string& path) {
    auto payload = loadXnbPayload(path);
    ContentReader reader(std::move(payload), path, nullptr);
    return reader.readTypeTableOnly();
}

// ---------------------------------------------------------------------------
// Structural verification
// ---------------------------------------------------------------------------
namespace {

// Expected size of one mip level for a surface format, or -1 if unknown.
int64_t expectedLevelSize(SurfaceFormat fmt, int32_t w, int32_t h) {
    auto blocks = [](int32_t dim) { return (int64_t)((dim + 3) / 4); };
    switch (fmt) {
        case SurfaceFormat::Color: return (int64_t)w * h * 4;
        case SurfaceFormat::Bgr565:
        case SurfaceFormat::Bgra5551:
        case SurfaceFormat::Bgra4444: return (int64_t)w * h * 2;
        case SurfaceFormat::Dxt1: return blocks(w) * blocks(h) * 8;
        case SurfaceFormat::Dxt3:
        case SurfaceFormat::Dxt5: return blocks(w) * blocks(h) * 16;
        case SurfaceFormat::NormalizedByte2: return (int64_t)w * h * 2;
        case SurfaceFormat::NormalizedByte4: return (int64_t)w * h * 4;
        case SurfaceFormat::Rgba1010102: return (int64_t)w * h * 4;
        case SurfaceFormat::Rg32: return (int64_t)w * h * 8;
        case SurfaceFormat::Rgba64: return (int64_t)w * h * 8;
        case SurfaceFormat::Alpha8: return (int64_t)w * h;
        case SurfaceFormat::Single: return (int64_t)w * h * 4;
        case SurfaceFormat::Vector2: return (int64_t)w * h * 8;
        case SurfaceFormat::Vector4: return (int64_t)w * h * 16;
        case SurfaceFormat::HalfSingle: return (int64_t)w * h * 2;
        case SurfaceFormat::HalfVector2: return (int64_t)w * h * 4;
        case SurfaceFormat::HalfVector4: return (int64_t)w * h * 8;
        case SurfaceFormat::Bgr32: return (int64_t)w * h * 4;
        case SurfaceFormat::Bgra32: return (int64_t)w * h * 4;
        default: return -1;
    }
}

std::string sharedTypeName(const SharedResource& sr) {
    struct Visitor {
        const char* operator()(std::shared_ptr<VertexBuffer>) const { return "VertexBuffer"; }
        const char* operator()(std::shared_ptr<IndexBuffer>) const { return "IndexBuffer"; }
        const char* operator()(std::shared_ptr<Effect>) const { return "Effect"; }
        const char* operator()(std::shared_ptr<BasicEffectMaterial>) const { return "BasicEffectMaterial"; }
        const char* operator()(std::shared_ptr<SkinnedEffectMaterial>) const { return "SkinnedEffectMaterial"; }
    };
    return std::visit(Visitor{}, sr.value);
}

}  // namespace

std::vector<std::string> verifyAsset(const ParsedAsset& asset) {
    std::vector<std::string> problems;
    auto& name = asset.assetName;
    auto bad = [&](const std::string& msg) { problems.push_back(name + ": " + msg); };

    if (asset.texture) {
        const auto& tex = *asset.texture;
        for (size_t i = 0; i < tex.levels.size(); i++) {
            int32_t w = std::max(tex.width >> static_cast<int>(i), 1);
            int32_t h = std::max(tex.height >> static_cast<int>(i), 1);
            int64_t expected = expectedLevelSize(tex.format, w, h);
            if (expected >= 0 && (int64_t)tex.levels[i].data.size() != expected) {
                bad("texture mip " + std::to_string(i) + " size " +
                    std::to_string(tex.levels[i].data.size()) + " != expected " +
                    std::to_string(expected) + " for format " +
                    std::to_string(static_cast<int>(tex.format)));
            }
        }
    }

    if (asset.model) {
        const auto& model = *asset.model;
        for (size_t mi = 0; mi < model.meshes.size(); mi++) {
            const auto& mesh = model.meshes[mi];
            for (size_t pi = 0; pi < mesh.parts.size(); pi++) {
                const auto& part = mesh.parts[pi];
                std::string where = "mesh '" + mesh.name + "' part " + std::to_string(pi) + ": ";

                // Shared-resource indices must exist and have the right type.
                auto checkRef = [&](int32_t idx, const char* what, const std::vector<std::string>& wantTypes)
                    -> const cmz::SharedResource* {
                    if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) {
                        bad(where + what + " index " + std::to_string(idx) + " out of range (have " +
                            std::to_string(asset.sharedResources.size()) + " shared resources)");
                        return nullptr;
                    }
                    const SharedResource& sr = asset.sharedResources[idx];
                    std::string got = sharedTypeName(sr);
                    bool ok = false;
                    for (const auto& want : wantTypes)
                        if (got == want) ok = true;
                    if (!ok) {
                        bad(where + what + " index " + std::to_string(idx) + " points to a " +
                            got + ", expected one of:");
                        for (const auto& want : wantTypes) bad(where + "  - " + want);
                        return nullptr;
                    }
                    return &sr;
                };

                const SharedResource* vbSr = checkRef(part.vertexBufferIndex, "vertex buffer", {"VertexBuffer"});
                const SharedResource* ibSr = checkRef(part.indexBufferIndex, "index buffer", {"IndexBuffer"});
                // The effect slot holds a compiled/DNA effect or a BasicEffect material.
                checkRef(part.effectIndex, "effect", {"Effect", "BasicEffectMaterial", "SkinnedEffectMaterial"});

                if (vbSr) {
                    const auto& vb = *std::get<std::shared_ptr<VertexBuffer>>(vbSr->value);
                    if (part.vertexOffset < 0 || part.numVertices < 0 ||
                        (int64_t)part.vertexOffset + part.numVertices > (int64_t)vb.vertexCount) {
                        bad(where + "vertex range [" + std::to_string(part.vertexOffset) + ", " +
                            std::to_string(part.vertexOffset + part.numVertices) + ") exceeds vertex count " +
                            std::to_string(vb.vertexCount));
                    }
                    // Declaration sanity: every element must fit in the stride.
                    int stride = vb.declaration.vertexStride;
                    for (const auto& el : vb.declaration.elements) {
                        int elSize = vertexElementFormatSize(el.format);
                        if (el.offset < 0 || el.offset + elSize > stride) {
                            bad(where + "vertex element at offset " + std::to_string(el.offset) +
                                " (size " + std::to_string(elSize) + ") exceeds stride " +
                                std::to_string(stride));
                            break;
                        }
                    }
                }

                if (ibSr) {
                    const auto& ib = *std::get<std::shared_ptr<IndexBuffer>>(ibSr->value);
                    uint32_t indexCount = ib.indexCount();
                    if (part.startIndex < 0 || part.primitiveCount < 0 ||
                        (int64_t)part.startIndex + (int64_t)part.primitiveCount * 3 > (int64_t)indexCount) {
                        bad(where + "index range [" + std::to_string(part.startIndex) + ", " +
                            std::to_string(part.startIndex + part.primitiveCount * 3) +
                            ") exceeds index count " + std::to_string(indexCount));
                    }
                }
            }
        }
    }

    return problems;
}

}  // namespace cmz