// Uploads parsed XNA textures to OpenGL textures. Handles the surface formats
// CastleMiner Z actually uses (DXT1/3/5 compressed + 16/32-bit uncompressed).
// Uncompressed data is converted to RGBA8 on the CPU; compressed data is
// uploaded as-is via glCompressedTexImage2D.
#pragma once

#include <GL/glcorearb.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "parsing/XnbTypes.h"

namespace cmz {

class TextureCache {
public:
    // Returns a GL texture id for `tex`, uploading on first use. `key`
    // identifies the texture for caching (typically the resolved asset path).
    // Returns 0 if the format is unsupported / upload fails.
    GLuint getOrCreate(const std::string& key, const Texture2D& tex);

    // Uploads a parsed XNA TextureCube as an OpenGL cubemap (skyboxes etc.).
    // Face order in the asset matches GL's (positive X, negative X, ...).
    // Returns 0 on failure. Cached under `key`.
    GLuint getOrCreateCube(const std::string& key, const TextureCube& tex);

    // Delete every cached texture and reset.
    void clear();

    ~TextureCache() { clear(); }

private:
    std::unordered_map<std::string, GLuint> cache_;
    bool s3tcSupported_ = false;
    bool queried_ = false;

    bool s3tc();  // lazy extension query
};

}  // namespace cmz