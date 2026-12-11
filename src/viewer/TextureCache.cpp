// TextureCache implementation (see TextureCache.h).
#define GL_GLEXT_PROTOTYPES
#include "viewer/TextureCache.h"

#include <cstdio>
#include <cstring>

namespace cmz {

namespace {

// Blocks along one axis for a DXT-compressed mip (4x4 pixel blocks).
inline int blocks(int dim) { return (dim + 3) / 4; }

// Compressed byte size for one DXT mip level.
inline size_t compressedSize(SurfaceFormat fmt, int w, int h) {
    switch (fmt) {
        case SurfaceFormat::Dxt1: return (size_t)blocks(w) * blocks(h) * 8;
        case SurfaceFormat::Dxt3:
        case SurfaceFormat::Dxt5: return (size_t)blocks(w) * blocks(h) * 16;
        default: return 0;
    }
}

bool isCompressed(SurfaceFormat fmt) {
    return fmt == SurfaceFormat::Dxt1 || fmt == SurfaceFormat::Dxt3 || fmt == SurfaceFormat::Dxt5;
}

// Convert a BGRA/BGR32 32-bit level to RGBA8 (swapping R and B).
std::vector<uint8_t> bgra32ToRgba(const std::vector<uint8_t>& src, bool keepAlpha) {
    std::vector<uint8_t> out(src.size());
    for (size_t i = 0; i + 3 < src.size(); i += 4) {
        out[i + 0] = src[i + 2];  // R <- B
        out[i + 1] = src[i + 1];  // G
        out[i + 2] = src[i + 0];  // B <- R
        out[i + 3] = keepAlpha ? src[i + 3] : uint8_t(255);
    }
    return out;
}

// Expand a 16-bit Bgr565 level to RGBA8.
std::vector<uint8_t> bgr565ToRgba(const std::vector<uint8_t>& src) {
    std::vector<uint8_t> out;
    out.reserve(src.size() / 2 * 4);
    for (size_t i = 0; i + 1 < src.size(); i += 2) {
        uint16_t v = uint16_t(src[i] | (src[i + 1] << 8));
        uint8_t r = uint8_t(((v >> 11) & 0x1F) * 255 / 31);
        uint8_t g = uint8_t(((v >> 5) & 0x3F) * 255 / 63);
        uint8_t b = uint8_t((v & 0x1F) * 255 / 31);
        out.insert(out.end(), {r, g, b, 255});
    }
    return out;
}

// Expand a 16-bit Bgra5551 level to RGBA8.
std::vector<uint8_t> bgra5551ToRgba(const std::vector<uint8_t>& src) {
    std::vector<uint8_t> out;
    out.reserve(src.size() / 2 * 4);
    for (size_t i = 0; i + 1 < src.size(); i += 2) {
        uint16_t v = uint16_t(src[i] | (src[i + 1] << 8));
        uint8_t r = uint8_t(((v >> 11) & 0x1F) * 255 / 31);
        uint8_t g = uint8_t(((v >> 6) & 0x1F) * 255 / 31);
        uint8_t b = uint8_t(((v >> 1) & 0x1F) * 255 / 31);
        uint8_t a = (v & 1) ? 255 : 0;
        out.insert(out.end(), {r, g, b, a});
    }
    return out;
}

// Expand a 16-bit Bgra4444 level to RGBA8.
std::vector<uint8_t> bgra4444ToRgba(const std::vector<uint8_t>& src) {
    std::vector<uint8_t> out;
    out.reserve(src.size() / 2 * 4);
    for (size_t i = 0; i + 1 < src.size(); i += 2) {
        uint16_t v = uint16_t(src[i] | (src[i + 1] << 8));
        uint8_t a = uint8_t(((v >> 12) & 0xF) * 255 / 15);
        uint8_t r = uint8_t(((v >> 8) & 0xF) * 255 / 15);
        uint8_t g = uint8_t(((v >> 4) & 0xF) * 255 / 15);
        uint8_t b = uint8_t((v & 0xF) * 255 / 15);
        out.insert(out.end(), {r, g, b, a});
    }
    return out;
}

}  // namespace

// Uploads all mip levels of one face to `target` (GL_TEXTURE_2D or a cube
// face). Returns false if any level fails (logs to stderr).
bool uploadLevels(const std::string& key, SurfaceFormat format,
                  const std::vector<Texture2DLevel>& levels, GLenum target,
                  bool hasS3TC) {
    const bool compressed = isCompressed(format);
    if (compressed && !hasS3TC) {
        std::fprintf(stderr, "[texcache] S3TC not available for compressed format\n");
        return false;
    }
    for (size_t level = 0; level < levels.size(); level++) {
        const auto& lvl = levels[level];
        if (lvl.width <= 0 || lvl.height <= 0) {
            std::fprintf(stderr, "[texcache] %s: level %zu has bad size %dx%d\n",
                         key.c_str(), level, lvl.width, lvl.height);
            return false;
        }
        if (compressed) {
            size_t expect = compressedSize(format, lvl.width, lvl.height);
            if (lvl.data.size() < expect) {
                std::fprintf(stderr,
                             "[texcache] %s level %zu: have %zu bytes, need %zu (fmt %d %dx%d)\n",
                             key.c_str(), level, lvl.data.size(), expect, (int)format,
                             lvl.width, lvl.height);
                return false;
            }
            GLenum internal =
                format == SurfaceFormat::Dxt1 ? GL_COMPRESSED_RGBA_S3TC_DXT1_EXT :
                format == SurfaceFormat::Dxt3 ? GL_COMPRESSED_RGBA_S3TC_DXT3_EXT :
                                                GL_COMPRESSED_RGBA_S3TC_DXT5_EXT;
            glCompressedTexImage2D(target, GLint(level), internal, lvl.width, lvl.height,
                                   0, GLsizei(expect), lvl.data.data());
        } else {
            // Uncompressed: convert to RGBA8 on the CPU.
            std::vector<uint8_t> rgba;
            switch (format) {
                case SurfaceFormat::Color:
                case SurfaceFormat::Bgra32:
                case SurfaceFormat::Bgr32:
                case SurfaceFormat::ColorSRgb:
                case SurfaceFormat::Bgra32SRgb:
                case SurfaceFormat::Bgr32SRgb:
                    rgba = bgra32ToRgba(lvl.data, format != SurfaceFormat::Bgr32 &&
                                                           format != SurfaceFormat::Bgr32SRgb);
                    break;
                case SurfaceFormat::Bgr565:
                    rgba = bgr565ToRgba(lvl.data);
                    break;
                case SurfaceFormat::Bgra5551:
                    rgba = bgra5551ToRgba(lvl.data);
                    break;
                case SurfaceFormat::Bgra4444:
                    rgba = bgra4444ToRgba(lvl.data);
                    break;
                default:
                    std::fprintf(stderr, "[texcache] %s: unsupported format %d\n",
                                 key.c_str(), (int)format);
                    return false;
            }
            glTexImage2D(target, GLint(level), GL_RGBA8, lvl.width, lvl.height, 0,
                         GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        }
    }
    return true;
}

bool TextureCache::s3tc() {
    if (queried_) return s3tcSupported_;
    queried_ = true;
    // Core-profile enumeration (glGetString(GL_EXTENSIONS) is unreliable on
    // some drivers); walk GL_EXTENSIONS with glGetStringi.
    GLint count = 0;
    glGetIntegerv(GL_NUM_EXTENSIONS, &count);
    std::string s;
    for (GLint i = 0; i < count; i++) {
        const char* name = (const char*)glGetStringi(GL_EXTENSIONS, GLuint(i));
        if (name) { s += name; s += ' '; }
    }
    if (s.empty()) {
        std::fprintf(stderr, "[texcache] no extensions enumerated (num=%d); "
                     "GL_VENDOR=%s GL_RENDERER=%s\n", (int)count,
                     (const char*)glGetString(GL_VENDOR), (const char*)glGetString(GL_RENDERER));
        return false;
    }
    s3tcSupported_ = s.find("EXT_texture_compression_s3tc") != std::string::npos ||
                     s.find("ARB_texture_compression") != std::string::npos ||
                     s.find("3DS TC") != std::string::npos;
    if (!s3tcSupported_)
        std::fprintf(stderr, "[texcache] no S3TC among %d extensions\n", (int)count);
    return s3tcSupported_;
}

void TextureCache::clear() {
    for (auto& kv : cache_) glDeleteTextures(1, &kv.second);
    cache_.clear();
}

GLuint TextureCache::getOrCreate(const std::string& key, const Texture2D& tex) {
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;

    if (tex.levels.empty() || tex.width <= 0 || tex.height <= 0) {
        std::fprintf(stderr, "[texcache] %s: unusable texture (%zu levels, %dx%d)\n", key.c_str(),
                     tex.levels.size(), tex.width, tex.height);
        return 0;
    }

    const bool compressed = isCompressed(tex.format);
    if (compressed && !s3tc()) {
        std::fprintf(stderr, "[texcache] S3TC not available for compressed format\n");
        return 0;
    }

    GLuint id = 0;
    glGenTextures(1, &id);
    if (!id) return 0;
    glBindTexture(GL_TEXTURE_2D, id);

    // Default sampling: linear + linear-mipmap (mips are provided by the asset).
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER,
                    tex.levels.size() > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (tex.levels.size() > 1) {
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GLint(tex.levels.size() - 1));
    }

    bool ok = uploadLevels(key, tex.format, tex.levels, GL_TEXTURE_2D, true);

    glBindTexture(GL_TEXTURE_2D, 0);

    if (!ok) {
        glDeleteTextures(1, &id);
        return 0;
    }

    cache_.emplace(key, id);
    return id;
}

GLuint TextureCache::getOrCreateCube(const std::string& key, const TextureCube& tex) {
    auto it = cache_.find(key);
    if (it != cache_.end()) return it->second;

    if (tex.levels <= 0 || tex.size <= 0 || tex.faces.size() != size_t(tex.levels) * 6) {
        std::fprintf(stderr,
                     "[texcache] %s: unusable cube (%d levels, size %d, %zu faces)\n",
                     key.c_str(), tex.levels, tex.size, tex.faces.size());
        return 0;
    }
    if (isCompressed(tex.format) && !s3tc()) {
        std::fprintf(stderr, "[texcache] S3TC not available for compressed cube format\n");
        return 0;
    }

    GLuint id = 0;
    glGenTextures(1, &id);
    if (!id) return 0;
    glBindTexture(GL_TEXTURE_CUBE_MAP, id);

    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER,
                    tex.levels > 1 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    if (tex.levels > 1) {
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
        glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, GLint(tex.levels - 1));
    }

    bool ok = true;
    for (int face = 0; face < 6 && ok; face++) {
        // XNA face order matches GL's: +X, -X, +Y, -Y, +Z, -Z.
        GLenum target = GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face);
        std::vector<Texture2DLevel> faceLevels(size_t(tex.levels));
        for (int level = 0; level < tex.levels; level++)
            faceLevels[size_t(level)] = tex.face(face, level);
        if (!uploadLevels(key, tex.format, faceLevels, target, true)) ok = false;
    }

    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);

    if (!ok) {
        glDeleteTextures(1, &id);
        return 0;
    }

    cache_.emplace(key, id);
    return id;
}

}  // namespace cmz