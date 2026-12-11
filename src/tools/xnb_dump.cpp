// xnb_dump - command-line tool for parsing and auditing CastleMiner Z .xnb
// assets. Used during development to verify the parser against real files.
//
// Usage:
//   xnb_dump <file.xnb>...          Detailed dump of each asset.
//   xnb_dump --scan <dir>           Parse every .xnb under <dir>, one line
//                                   each; exit code 1 if anything fails.
//   xnb_dump --types <file.xnb>     List the type-reader table only.
//
// Options:
//   --no-verify                     Skip structural verification.
//   --quiet                         Only print failures (scan mode).

#include "parsing/ModelLoader.h"
#include "parsing/XnbFile.h"

#include <cstdio>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

int gVerify = 1;
bool gQuiet = false;

struct SharedResourcePrinter {
    size_t i;
    void operator()(std::shared_ptr<cmz::VertexBuffer> vb) const {
        std::cout << "    [" << i << "] VertexBuffer stride=" << vb->declaration.vertexStride
                  << " count=" << vb->vertexCount << " bytes=" << vb->data.size() << "\n";
        for (const auto& el : vb->declaration.elements) {
            std::cout << "        elem off=" << el.offset << " fmt=" << (int)el.format
                      << " usage=" << (int)el.usage << " idx=" << el.usageIndex << "\n";
        }
    }
    void operator()(std::shared_ptr<cmz::IndexBuffer> ib) const {
        std::cout << "    [" << i << "] IndexBuffer " << (ib->sixteenBits ? "16" : "32")
                  << "-bit count=" << ib->indexCount() << " bytes=" << ib->data.size() << "\n";
    }
    void operator()(std::shared_ptr<cmz::Effect> fx) const {
        std::cout << "    [" << i << "] Effect bytecode=" << fx->bytecode.size()
                  << " externalRef='" << fx->externalRef << "' params=" << fx->parameters.size() << "\n";
        for (const auto& p : fx->parameters) {
            if (p.externalTexture)
                std::cout << "        tex '" << p.name << "' -> " << *p.externalTexture << "\n";
            else if (p.intValue)
                std::cout << "        int '" << p.name << "' = " << *p.intValue << "\n";
            else if (p.floatValue)
                std::cout << "        float '" << p.name << "' = " << *p.floatValue << "\n";
            else if (p.boolValue)
                std::cout << "        bool '" << p.name << "' = " << *p.boolValue << "\n";
            else if (p.stringValue)
                std::cout << "        string '" << p.name << "' = '" << *p.stringValue << "'\n";
            else if (p.vec3Value)
                std::cout << "        vec3 '" << p.name << "'\n";
            else if (p.vec4Value)
                std::cout << "        vec4 '" << p.name << "'\n";
            else if (p.matValue)
                std::cout << "        matrix '" << p.name << "'\n";
            else if (p.arraySize > 0)
                std::cout << "        array[" << p.arraySize << "] '" << p.name << "' type=" << p.arrayType
                          << "\n";
            else
                std::cout << "        ??? '" << p.name << "'\n";
        }
    }
    void operator()(std::shared_ptr<cmz::BasicEffectMaterial> mat) const {
        std::cout << "    [" << i << "] BasicEffect tex='" << mat->externalTexture << "' diffuse=("
                  << mat->diffuseColor.x << ", " << mat->diffuseColor.y << ", " << mat->diffuseColor.z
                  << ") alpha=" << mat->alpha << " specPow=" << mat->specularPower
                  << " vcol=" << (mat->vertexColorEnabled ? 1 : 0) << "\n";
    }
    void operator()(std::shared_ptr<cmz::SkinnedEffectMaterial> mat) const {
        std::cout << "    [" << i << "] SkinnedEffect tex='" << mat->textureName << "' weights="
                  << mat->weightsPerVertex << " A=(" << mat->colorA.x << ", " << mat->colorA.y << ", "
                  << mat->colorA.z << ") C=(" << mat->colorC.x << ", " << mat->colorC.y << ", "
                  << mat->colorC.z << ") alpha=" << mat->alpha << " specPow=" << mat->specularPower << "\n";
    }
};

void dumpDetailed(const cmz::ParsedAsset& asset) {
    std::cout << "=== " << asset.assetName << " ===\n";
    std::cout << "  reader: " << asset.readerType << "\n";

    if (asset.model) {
        const auto& m = *asset.model;
        std::cout << "  Model: " << m.bones.size() << " bones, " << m.meshes.size()
                  << " meshes, root bone " << m.rootBoneIndex << "\n";
        if (m.skin) {
            std::cout << "    model skin: clips=" << m.skin->clips.size()
                      << " bindPoses=" << m.skin->inverseBindPose.size()
                      << " bones=" << (m.skin->skeleton ? m.skin->skeleton->bones.size() : 0) << "\n";
            for (const auto& [clipName, clip] : m.skin->clips)
                if (clip)
                    std::cout << "      clip '" << clipName << "' fps=" << clip->frameRate
                              << " dur=" << clip->durationTicks << "\n";
        }
        for (size_t i = 0; i < m.meshes.size(); i++) {
            const auto& mesh = m.meshes[i];
            std::cout << "    mesh[" << i << "] '" << mesh.name << "' bone " << mesh.parentBoneIndex
                      << " sphere c=(" << mesh.boundingSphere.center.x << ", " << mesh.boundingSphere.center.y
                      << ", " << mesh.boundingSphere.center.z << ") r=" << mesh.boundingSphere.radius
                      << " parts=" << mesh.parts.size();
            if (mesh.skin) std::cout << " skin(clips=" << mesh.skin->clips.size() << ",bones="
                                     << (mesh.skin->skeleton ? mesh.skin->skeleton->bones.size() : 0) << ")";
            if (mesh.material) std::cout << " material(tex='" << mesh.material->externalTexture << "')";
            std::cout << "\n";
            for (size_t j = 0; j < mesh.parts.size(); j++) {
                const auto& p = mesh.parts[j];
                std::cout << "      part[" << j << "] verts[" << p.vertexOffset << ", +" << p.numVertices
                          << "] idx[" << p.startIndex << ", +" << p.primitiveCount * 3 << "] tris="
                          << p.primitiveCount << " vb=" << p.vertexBufferIndex << " ib=" << p.indexBufferIndex
                          << " fx=" << p.effectIndex << "\n";
            }
        }
        std::cout << "  Shared resources: " << asset.sharedResources.size() << "\n";
        for (size_t i = 0; i < asset.sharedResources.size(); i++) {
            const auto& sr = asset.sharedResources[i];
            std::visit(SharedResourcePrinter{i}, sr.value);
        }
    }

    if (asset.texture) {
        const auto& t = *asset.texture;
        std::cout << "  Texture2D: format=" << (int)t.format << " " << t.width << "x" << t.height << " mips="
                  << t.levels.size() << "\n";
        for (size_t i = 0; i < t.levels.size(); i++)
            std::cout << "    mip[" << i << "] " << t.levels[i].width << "x" << t.levels[i].height << " = "
                      << t.levels[i].data.size() << " bytes\n";
    }

    if (asset.effect) {
        const auto& e = *asset.effect;
        std::cout << "  Effect: bytecode=" << e.bytecode.size() << " externalRef='" << e.externalRef
                  << "' params=" << e.parameters.size() << "\n";
        for (const auto& p : e.parameters) {
            if (p.externalTexture)
                std::cout << "    tex '" << p.name << "' -> " << *p.externalTexture << "\n";
            else
                std::cout << "    param '" << p.name << "' (type=" << p.arrayType << " size=" << p.arraySize
                          << ")\n";
        }
    }

    if (asset.animation) {
        const auto& a = *asset.animation;
        std::cout << "  AnimationClip: '" << a.name << "' fps=" << a.frameRate << " ticks=" << a.durationTicks
                  << " boneTracks=" << a.positions.size() << "\n";
        for (size_t i = 0; i < a.positions.size(); i++)
            std::cout << "    bone[" << i << "] pos=" << a.positions[i].size() << " rot=" << a.rotations[i].size()
                      << " scale=" << a.scales[i].size() << "\n";
    }

    if (asset.spriteManager) {
        const auto& s = *asset.spriteManager;
        std::cout << "  SpriteManager: " << s.sprites.size() << " sprites";
        if (s.texture) std::cout << " tex " << s.texture->width << "x" << s.texture->height;
        std::cout << "\n";
        for (const auto& sp : s.sprites)
            std::cout << "    '" << sp.name << "' (" << sp.x << "," << sp.y << ") " << sp.w << "x" << sp.h << "\n";
    }

    if (asset.textureCube) {
        const auto& c = *asset.textureCube;
        std::cout << "  TextureCube: format=" << (int)c.format << " size=" << c.size << " levels=" << c.levels
                  << " faces=" << (c.faces.size() / std::max(c.levels, 1)) << "\n";
    }

    if (asset.font) {
        const auto& f = *asset.font;
        std::cout << "  SpriteFont: glyphs=" << f.glyphs.size() << " chars=" << f.charMap.size()
                  << " lineSpacing=" << f.lineSpacing << " spacing=" << f.spacing
                  << " kerning=" << f.kerning.size();
        if (f.defaultCharacter) std::cout << " default='" << static_cast<char>(*f.defaultCharacter) << "'";
        if (f.texture) std::cout << " tex " << f.texture->width << "x" << f.texture->height;
        std::cout << "\n";
    }

    if (asset.particleEffect) {
        const auto& p = *asset.particleEffect;
        std::cout << "  ParticleEffect: tex='" << p.texturePath << "' ref='" << p.textureAssetRef
                  << "' tiles=" << p.numTilesWide << "x" << p.numTilesHigh
                  << " blend=" << p.blendMode << " tech=" << p.technique
                  << " pps=" << p.particlesPerSecond << " life=" << p.particleLifeTime
                  << " startSize=" << p.minStartSize << ".." << p.maxStartSize << "\n";
    }

    if (asset.skinnedAnimation) {
        const auto& s = *asset.skinnedAnimation;
        std::cout << "  SkinnedAnimationData: clips=" << s.clips.size()
                  << " bindPoses=" << s.inverseBindPose.size();
        if (s.skeleton) std::cout << " bones=" << s.skeleton->bones.size();
        std::cout << "\n";
        for (const auto& [name, clip] : s.clips) {
            if (clip)
                std::cout << "    clip '" << name << "' fps=" << clip->frameRate
                          << " tracks=" << clip->positions.size() << "\n";
        }
    }

    if (!asset.externalReferences.empty()) {
        std::cout << "  External references:\n";
        for (const auto& r : asset.externalReferences)
            std::cout << "    " << r.assetPath << " (" << r.referencedType << ")\n";
    }

    for (const auto& w : asset.warnings) std::cout << "  WARNING: " << w << "\n";
}

int dumpFile(const std::string& path) {
    try {
        cmz::ParsedAsset asset = cmz::loadAsset(path);
        dumpDetailed(asset);

        if (gVerify) {
            auto problems = cmz::verifyAsset(asset);
            for (const auto& p : problems) std::cout << "  VERIFY: " << p << "\n";
            if (!problems.empty()) return 1;
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL " << path << ": " << e.what() << "\n";
        return 1;
    }
}

int scanDir(const fs::path& root) {
    int total = 0, failed = 0, warned = 0;
    std::vector<std::string> failures;

    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (!entry.is_regular_file()) continue;
        if (entry.path().extension() != ".xnb") continue;

        total++;
        std::string kind = "?";
        try {
            auto tree = cmz::loadAssetTree(entry.path().string());
            // The tree includes referenced assets; the first entry is the root.
            const auto& asset = tree.front();

            if (asset.model) kind = "model";
            else if (asset.texture) kind = "texture";
            else if (asset.textureCube) kind = "cubetexture";
            else if (!asset.textureArray.empty()) kind = "textures[" + std::to_string(asset.textureArray.size()) + "]";
            else if (asset.effect) kind = "effect";
            else if (asset.animation) kind = "animation";
            else if (asset.spriteManager) kind = "sprites";
            else if (asset.font) kind = "font";
            else if (asset.particleEffect) kind = "particle";
            else if (asset.skinnedAnimation) kind = "skinnedanim";
            else kind = "other(" + asset.readerType.substr(0, asset.readerType.find(',')) + ")";

            int nProblems = 0;
            if (gVerify) {
                for (const auto& a : tree) {
                    auto problems = cmz::verifyAsset(a);
                    nProblems += (int)problems.size();
                }
            }
            if (!asset.warnings.empty() || nProblems > 0) warned++;

            if (!gQuiet) {
                std::cout << (nProblems ? "WARN " : "OK   ") << fs::relative(entry.path(), root).string()
                          << "  [" << kind << "]" << (nProblems ? "  problems=" + std::to_string(nProblems) : "")
                          << (asset.warnings.empty() ? "" : "  warnings=" + std::to_string(asset.warnings.size()))
                          << "\n";
            }
        } catch (const std::exception& e) {
            failed++;
            failures.push_back(entry.path().string() + ": " + e.what());
            std::cerr << "FAIL " << entry.path().string() << ": " << e.what() << "\n";
        }
    }

    std::cout << "\nScanned " << total << " assets: " << (total - failed) << " ok, " << failed << " failed, "
              << warned << " with warnings/problems.\n";
    if (!failures.empty()) {
        std::cout << "\nFailures:\n";
        for (const auto& f : failures) std::cout << "  " << f << "\n";
    }
    return failed == 0 ? 0 : 1;
}

void printUsage() {
    std::cerr << "Usage:\n"
              << "  xnb_dump <file.xnb>...        Detailed dump\n"
              << "  xnb_dump --scan <dir>         Scan all .xnb files under <dir>\n"
              << "  xnb_dump --types <file.xnb>   List type-reader table\n"
              << "  xnb_dump --payload <file.xnb> Dump decompressed payload (hex)\n"
              << "Options: --no-verify  --quiet\n";
}

}  // namespace

int main(int argc, char** argv) {
    std::vector<std::string> args(argv + 1, argv + argc);
    if (args.empty()) {
        printUsage();
        return 2;
    }

    for (size_t i = 0; i < args.size(); i++) {
        if (args[i] == "--no-verify") { gVerify = 0; continue; }
        if (args[i] == "--quiet") { gQuiet = true; continue; }

        if (args[i] == "--scan" && i + 1 < args.size()) {
            return scanDir(args[++i]);
        }
        if (args[i] == "--payload" && i + 1 < args.size()) {
            try {
                cmz::XnbHeader hdr;
                auto payload = cmz::loadXnbPayload(args[++i], &hdr);
                std::cout << "payload bytes: " << payload.size() << "\n";
                for (size_t j = 0; j < payload.size(); j++) {
                    printf("%02x ", payload[j]);
                    if ((j & 15) == 15) std::cout << "\n";
                }
                std::cout << "\n";
                return 0;
            } catch (const std::exception& e) {
                std::cerr << "FAIL: " << e.what() << "\n";
                return 1;
            }
        }
        if (args[i] == "--types" && i + 1 < args.size()) {
            try {
                auto readers = cmz::listTypeReaders(args[++i]);
                for (size_t j = 0; j < readers.size(); j++)
                    std::cout << "[" << j << "] " << readers[j] << "\n";
                return 0;
            } catch (const std::exception& e) {
                std::cerr << "FAIL: " << e.what() << "\n";
                return 1;
            }
        }
        if (args[i].starts_with("--")) {
            std::cerr << "Unknown option: " << args[i] << "\n";
            printUsage();
            return 2;
        }
    }

    int rc = 0;
    for (const auto& a : args) {
        if (!a.starts_with("--")) rc |= dumpFile(a);
    }
    return rc;
}