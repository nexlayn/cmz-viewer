// ModelRenderer implementation (see ModelRenderer.h).
#define GL_GLEXT_PROTOTYPES
#include "viewer/ModelRenderer.h"

#include <algorithm>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace cmz {
namespace fs = std::filesystem;

namespace {

const char* kVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aColor;

uniform mat4 uMVP;

out vec3 vNormal;
out vec2 vUV;
out vec4 vColor;

void main() {
    vNormal = aNormal;
    vUV = aUV;
    vColor = aColor;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)GLSL";

const char* kFragmentShader = R"GLSL(#version 330 core
in vec3 vNormal;
in vec2 vUV;
in vec4 vColor;

uniform sampler2D uTex;
uniform bool uUseTex;
uniform bool uUseVColor;
uniform vec4 uDiffuse;
uniform vec3 uLightDir;

out vec4 FragColor;

void main() {
    vec4 base = uDiffuse;
    if (uUseTex) base *= texture(uTex, vUV);
    if (uUseVColor) base *= vColor;
    float ndl = max(dot(normalize(vNormal), normalize(uLightDir)), 0.0);
    vec3 lit = base.rgb * (0.4 + 0.6 * ndl);
    FragColor = vec4(lit, base.a);
}
)GLSL";

GLuint compile(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "[renderer] shader error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// Maps a vertex element to GL attribute metadata. Returns false if the
// element is not one the viewer shader consumes.
bool attributeFor(VertexElementUsage usage, int& location, int& components,
                  GLenum& glType, GLboolean& normalized) {
    switch (usage) {
        case VertexElementUsage::Position:
            location = 0; components = 3; glType = GL_FLOAT; normalized = GL_FALSE;
            return true;
        case VertexElementUsage::Normal:
            location = 1; components = 3; glType = GL_FLOAT; normalized = GL_FALSE;
            return true;
        case VertexElementUsage::TextureCoordinate:
            location = 2; components = 2; glType = GL_FLOAT; normalized = GL_FALSE;
            return true;
        case VertexElementUsage::Color:
            location = 3; components = 4; glType = GL_UNSIGNED_BYTE; normalized = GL_TRUE;
            return true;
        default:
            return false;  // tangent/binormal/blend data: unused in phase 2
    }
}

// Component count for a format (for position/normal sizing).
int formatComponents(VertexElementFormat f) {
    switch (f) {
        case VertexElementFormat::Single: return 1;
        case VertexElementFormat::Vector2: return 2;
        case VertexElementFormat::Vector3: return 3;
        case VertexElementFormat::Vector4: return 4;
        case VertexElementFormat::Color:
        case VertexElementFormat::Byte4: return 4;
        default: return 0;
    }
}

GLenum formatType(VertexElementFormat f) {
    switch (f) {
        case VertexElementFormat::Single:
        case VertexElementFormat::Vector2:
        case VertexElementFormat::Vector3:
        case VertexElementFormat::Vector4:
            return GL_FLOAT;
        case VertexElementFormat::Color:
        case VertexElementFormat::Byte4:
            return GL_UNSIGNED_BYTE;
        default:
            return GL_FLOAT;
    }
}

// Resolves a DNAEffect external-reference path against the owning asset's
// directory and canonicalizes it (matching how the loader resolved it).
std::string resolveRefKey(const std::string& assetPath, const std::string& ref) {
    std::string normalized = ref;
    for (char& c : normalized)
        if (c == '\\') c = '/';
    fs::path p = fs::path(assetPath).parent_path() / normalized;
    if (!p.has_extension()) p += ".xnb";
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(p, ec);
    return ec ? p.string() : canon.string();
}

}  // namespace

bool ModelRenderer::init() {
    GLuint vs = compile(GL_VERTEX_SHADER, kVertexShader);
    GLuint fs2 = compile(GL_FRAGMENT_SHADER, kFragmentShader);
    if (!vs || !fs2) return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs2);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs2);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "[renderer] link error:\n%s\n", log);
        glDeleteProgram(program_);
        program_ = 0;
        return false;
    }
    locMVP_ = glGetUniformLocation(program_, "uMVP");
    locUseTex_ = glGetUniformLocation(program_, "uUseTex");
    locUseVColor_ = glGetUniformLocation(program_, "uUseVColor");
    locTex_ = glGetUniformLocation(program_, "uTex");
    locDiffuse_ = glGetUniformLocation(program_, "uDiffuse");
    locLightDir_ = glGetUniformLocation(program_, "uLightDir");
    return true;
}

void ModelRenderer::shutdown() {
    if (program_) {
        glDeleteProgram(program_);
        program_ = 0;
    }
}

void ModelRenderer::clear(GpuModel& model) {
    for (auto& p : model.parts) {
        if (p.vao) glDeleteVertexArrays(1, &p.vao);
        if (p.skinVao) glDeleteVertexArrays(1, &p.skinVao);
        if (p.skinVbo) glDeleteBuffers(1, &p.skinVbo);
    }
    for (GLuint b : model.ownedBuffers) glDeleteBuffers(1, &b);
    model.parts.clear();
    model.ownedBuffers.clear();
}

void ModelRenderer::build(GpuModel& out, const ParsedAsset& asset,
                          const std::unordered_map<std::string, const Texture2D*>& textureIndex,
                          TextureCache& texCache) {
    if (!asset.model) return;
    const Model& m = *asset.model;

    // Does the model carry skinning data (model-level tag or any mesh tag)?
    bool hasSkinData = (bool)m.skin;
    if (!hasSkinData)
        for (const Mesh& mesh : m.meshes)
            if (mesh.skin) { hasSkinData = true; break; }

    // Shared vertex/index buffers, uploaded once each.
    std::unordered_map<int32_t, GLuint> vboFor, iboFor;
    auto vertexBuffer = [&](int32_t idx) -> const VertexBuffer* {
        if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) return nullptr;
        const SharedResource& sr = asset.sharedResources[idx];
        if (const auto* vb = std::get_if<std::shared_ptr<VertexBuffer>>(&sr.value)) return vb->get();
        return nullptr;
    };
    auto indexBuffer = [&](int32_t idx) -> const IndexBuffer* {
        if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) return nullptr;
        const SharedResource& sr = asset.sharedResources[idx];
        if (const auto* ib = std::get_if<std::shared_ptr<IndexBuffer>>(&sr.value)) return ib->get();
        return nullptr;
    };
    auto effectAt = [&](int32_t idx) -> const Effect* {
        if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) return nullptr;
        const SharedResource& sr = asset.sharedResources[idx];
        if (const auto* e = std::get_if<std::shared_ptr<Effect>>(&sr.value)) return e->get();
        return nullptr;
    };
    // Classic-build props carry their material in the part's effect slot as a
    // BasicEffect (external texture ref + tint) instead of a DNAEffect.
    auto basicEffectAt = [&](int32_t idx) -> const BasicEffectMaterial* {
        if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) return nullptr;
        const SharedResource& sr = asset.sharedResources[idx];
        if (const auto* e = std::get_if<std::shared_ptr<BasicEffectMaterial>>(&sr.value)) return e->get();
        return nullptr;
    };
    // Classic-build skinned characters carry a SkinnedEffect material instead.
    auto skinnedEffectAt = [&](int32_t idx) -> const SkinnedEffectMaterial* {
        if (idx < 0 || idx >= (int32_t)asset.sharedResources.size()) return nullptr;
        const SharedResource& sr = asset.sharedResources[idx];
        if (const auto* e = std::get_if<std::shared_ptr<SkinnedEffectMaterial>>(&sr.value)) return e->get();
        return nullptr;
    };
    auto loadTextureRef = [&](const std::string& ref) -> GLuint {
        std::string key = resolveRefKey(asset.assetName, ref);
        auto it = textureIndex.find(key);
        if (it == textureIndex.end() || !it->second) {
            std::fprintf(stderr, "[renderer] diffuse ref not in index: %s\n", key.c_str());
            return 0;
        }
        GLuint t = texCache.getOrCreate(key, *it->second);
        if (!t)
            std::fprintf(stderr, "[renderer] texture upload failed: %s (fmt %d)\n",
                         key.c_str(), (int)it->second->format);
        return t;
    };

    auto getVBO = [&](int32_t idx) -> GLuint {
        auto it = vboFor.find(idx);
        if (it != vboFor.end()) return it->second;
        const VertexBuffer* vb = vertexBuffer(idx);
        if (!vb || vb->data.empty()) return 0;
        GLuint b = 0;
        glGenBuffers(1, &b);
        glBindBuffer(GL_ARRAY_BUFFER, b);
        glBufferData(GL_ARRAY_BUFFER, ssize_t(vb->data.size()), vb->data.data(), GL_STATIC_DRAW);
        out.ownedBuffers.push_back(b);
        vboFor.emplace(idx, b);
        return b;
    };
    auto getIBO = [&](int32_t idx) -> GLuint {
        auto it = iboFor.find(idx);
        if (it != iboFor.end()) return it->second;
        const IndexBuffer* ib = indexBuffer(idx);
        if (!ib || ib->data.empty()) return 0;
        GLuint b = 0;
        glGenBuffers(1, &b);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, ssize_t(ib->data.size()), ib->data.data(), GL_STATIC_DRAW);
        out.ownedBuffers.push_back(b);
        iboFor.emplace(idx, b);
        return b;
    };

    for (size_t meshIdx = 0; meshIdx < m.meshes.size(); meshIdx++) {
        const Mesh& mesh = m.meshes[meshIdx];
        for (const MeshPart& part : mesh.parts) {
            GLuint vbo = getVBO(part.vertexBufferIndex);
            GLuint ibo = getIBO(part.indexBufferIndex);
            const VertexBuffer* vb = vertexBuffer(part.vertexBufferIndex);
            const IndexBuffer* ib = indexBuffer(part.indexBufferIndex);
            if (!vbo || !ibo || !vb || !ib) continue;

            GpuMeshPart gp;
            gp.meshIndex = (int32_t)meshIdx;
            gp.indexType = ib->sixteenBits ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
            gp.indexByteOffset = size_t(part.startIndex) * (ib->sixteenBits ? 2 : 4);
            gp.indexCount = GLsizei(part.primitiveCount) * 3;

            // Skinned part? Requires blend indices + weights in the vertex
            // declaration and skin data on the model (animator handles pose).
            int32_t blendIdxOff = -1, blendWOff = -1;
            for (const VertexElement& el : vb->declaration.elements) {
                if (el.usage == VertexElementUsage::BlendIndices) blendIdxOff = el.offset;
                if (el.usage == VertexElementUsage::BlendWeight) blendWOff = el.offset;
            }
            gp.skinned = hasSkinData && blendIdxOff >= 0 && blendWOff >= 0;

            if (gp.skinned) {
                // Source layout for the CPU skinning pass.
                gp.srcVB = vb;
                gp.vertOffset = part.vertexOffset;
                gp.vertCount = part.numVertices;
                gp.srcStride = vb->declaration.vertexStride;
                gp.srcBlendIdxOff = blendIdxOff;
                gp.srcBlendWOff = blendWOff;
                bool hasColorSrc = false;
                for (const VertexElement& el : vb->declaration.elements) {
                    switch (el.usage) {
                        case VertexElementUsage::Position: gp.srcPosOff = el.offset; break;
                        case VertexElementUsage::Normal: gp.srcNormOff = el.offset; break;
                        case VertexElementUsage::TextureCoordinate: gp.srcUVOff = el.offset; break;
                        case VertexElementUsage::Color:
                            gp.srcColorOff = el.offset;
                            hasColorSrc = true;
                            break;
                        default: break;
                    }
                }
                gp.useVertexColor = hasColorSrc;

                // Output layout: pos@0, normal@12, uv@24 [, color@32 (4 bytes)].
                gp.skinOutStride = hasColorSrc ? 36 : 32;
                gp.skinStaging.assign(size_t(part.numVertices) * (gp.skinOutStride / 4), 0.0f);

                glGenVertexArrays(1, &gp.skinVao);
                glGenBuffers(1, &gp.skinVbo);
                glBindVertexArray(gp.skinVao);
                glBindBuffer(GL_ARRAY_BUFFER, gp.skinVbo);
                glBufferData(GL_ARRAY_BUFFER,
                             ssize_t(gp.skinStaging.size() * sizeof(float)),
                             nullptr, GL_DYNAMIC_DRAW);
                glEnableVertexAttribArray(0);
                glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, gp.skinOutStride, (void*)0);
                glEnableVertexAttribArray(1);
                glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, gp.skinOutStride, (void*)12);
                glEnableVertexAttribArray(2);
                glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, gp.skinOutStride, (void*)24);
                if (hasColorSrc) {
                    glEnableVertexAttribArray(3);
                    glVertexAttribPointer(3, 4, GL_UNSIGNED_BYTE, GL_TRUE, gp.skinOutStride,
                                          (void*)32);
                }
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);
                glBindVertexArray(0);
            } else {
                glGenVertexArrays(1, &gp.vao);
                glBindVertexArray(gp.vao);
                glBindBuffer(GL_ARRAY_BUFFER, vbo);
                glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, ibo);

                const int32_t stride = vb->declaration.vertexStride;
                bool hasNormal = false, hasColor = false;
                for (const VertexElement& el : vb->declaration.elements) {
                    int loc, comps;
                    GLenum type;
                    GLboolean norm;
                    if (!attributeFor(el.usage, loc, comps, type, norm)) continue;
                    // Position/normal/UV want float attributes sized to the element.
                    if (loc == 0 || loc == 1) {
                        int fc = formatComponents(el.format);
                        if (fc >= 3) comps = 3;  // read first 3 components
                        type = formatType(el.format);
                        norm = (type == GL_UNSIGNED_BYTE) ? GL_TRUE : GL_FALSE;
                    }
                    glEnableVertexAttribArray(loc);
                    glVertexAttribPointer(loc, comps, type, norm, stride,
                                          (const void*)intptr_t(el.offset));
                    if (loc == 1) hasNormal = true;
                    if (loc == 3) hasColor = true;
                }
                glBindVertexArray(0);
                gp.hasNormal = hasNormal;
                gp.useVertexColor = hasColor;
            }

            // Texture: DNAEffect "DiffuseTexture" parameter -> texture asset.
            if (const Effect* eff = effectAt(part.effectIndex)) {
                for (const EffectParameterBinding& b : eff->parameters) {
                    if (b.name == "DiffuseTexture" && b.externalTexture) {
                        gp.texture = loadTextureRef(*b.externalTexture);
                        break;
                    }
                }
                // Diffuse tint, if the effect sets one.
                for (const EffectParameterBinding& b : eff->parameters) {
                    if (b.name == "DiffuseColor" && b.vec4Value) {
                        gp.diffuseColor = *b.vec4Value;
                        if (gp.diffuseColor.w == 0) gp.diffuseColor.w = 1;
                        break;
                    }
                }
            } else if (const BasicEffectMaterial* be = basicEffectAt(part.effectIndex)) {
                // Classic build: part material is a BasicEffect with an
                // external texture reference and a tint.
                if (!be->externalTexture.empty())
                    gp.texture = loadTextureRef(be->externalTexture);
                gp.diffuseColor.x = be->diffuseColor.x;
                gp.diffuseColor.y = be->diffuseColor.y;
                gp.diffuseColor.z = be->diffuseColor.z;
                gp.diffuseColor.w = be->alpha;
            } else if (const SkinnedEffectMaterial* se = skinnedEffectAt(part.effectIndex)) {
                // Classic skinned characters: SkinnedEffect material. The
                // three serialized colors are lighting state the game runtime
                // partially overwrites; use colorC as the tint when present,
                // else colorA, else white (textures carry the actual color).
                if (!se->textureName.empty())
                    gp.texture = loadTextureRef(se->textureName);
                auto nonBlack = [](const Vec3& c) {
                    return c.x != 0.0f || c.y != 0.0f || c.z != 0.0f;
                };
                const Vec3& tint = nonBlack(se->colorC) ? se->colorC
                                 : nonBlack(se->colorA) ? se->colorA
                                 : Vec3{1, 1, 1};
                gp.diffuseColor.x = tint.x;
                gp.diffuseColor.y = tint.y;
                gp.diffuseColor.z = tint.z;
                gp.diffuseColor.w = se->alpha;
            }
            // Mesh-level BasicEffect material as a fallback tint.
            if (mesh.material) {
                gp.diffuseColor.x = mesh.material->diffuseColor.x;
                gp.diffuseColor.y = mesh.material->diffuseColor.y;
                gp.diffuseColor.z = mesh.material->diffuseColor.z;
                gp.diffuseColor.w = mesh.material->alpha;
            }

            out.parts.push_back(gp);
        }
    }

    size_t textured = 0, skinned = 0;
    for (const auto& p : out.parts) {
        if (p.texture) textured++;
        if (p.skinned) skinned++;
    }
    std::fprintf(stderr, "[renderer] built %d parts (%d textured, %d skinned)\n",
                 (int)out.parts.size(), (int)textured, (int)skinned);
}

namespace {
inline float rdF(const uint8_t* p) {
    float f;
    std::memcpy(&f, p, sizeof(f));
    return f;
}
}  // namespace

void ModelRenderer::updateSkinned(GpuModel& model, const std::vector<Mat4>& skinMats) {
    if (skinMats.empty()) return;
    for (GpuMeshPart& gp : model.parts) {
        if (!gp.skinned || !gp.srcVB || gp.skinStaging.empty()) continue;
        const std::vector<uint8_t>& src = gp.srcVB->data;
        std::vector<float>& out = gp.skinStaging;
        const int32_t stride = gp.srcStride;
        size_t vi = 0;
        for (int32_t v = 0; v < gp.vertCount; v++) {
            const size_t vbase = size_t(gp.vertOffset + v) * stride;
            if (vbase + stride > src.size()) break;
            const uint8_t* b = src.data() + vbase;

            float px = 0, py = 0, pz = 0;
            float nx = 0, ny = 1, nz = 0;
            float u = 0, tv = 0;
            uint8_t c0 = 255, c1 = 255, c2 = 255, c3 = 255;
            if (gp.srcPosOff >= 0 && gp.srcPosOff + 12 <= stride) {
                px = rdF(b + gp.srcPosOff); py = rdF(b + gp.srcPosOff + 4);
                pz = rdF(b + gp.srcPosOff + 8);
            }
            if (gp.srcNormOff >= 0 && gp.srcNormOff + 12 <= stride) {
                nx = rdF(b + gp.srcNormOff); ny = rdF(b + gp.srcNormOff + 4);
                nz = rdF(b + gp.srcNormOff + 8);
            }
            if (gp.srcUVOff >= 0 && gp.srcUVOff + 8 <= stride) {
                u = rdF(b + gp.srcUVOff); tv = rdF(b + gp.srcUVOff + 4);
            }
            if (gp.srcColorOff >= 0 && gp.srcColorOff + 4 <= stride) {
                c0 = b[gp.srcColorOff]; c1 = b[gp.srcColorOff + 1];
                c2 = b[gp.srcColorOff + 2]; c3 = b[gp.srcColorOff + 3];
            }
            int32_t bi[4] = {0, 0, 0, 0};
            float bw[4] = {1, 0, 0, 0};
            if (gp.srcBlendIdxOff >= 0 && gp.srcBlendIdxOff + 4 <= stride)
                for (int k = 0; k < 4; k++) bi[k] = int32_t(b[gp.srcBlendIdxOff + k]);
            if (gp.srcBlendWOff >= 0 && gp.srcBlendWOff + 16 <= stride)
                for (int k = 0; k < 4; k++) bw[k] = rdF(b + gp.srcBlendWOff + k * 4);

            // Weighted blend of skin matrices.
            float M[16] = {0};
            for (int k = 0; k < 4; k++) {
                int32_t idx = bi[k];
                float w = bw[k];
                if (idx < 0 || size_t(idx) >= skinMats.size() || w == 0.0f) continue;
                const Mat4& S = skinMats[size_t(idx)];
                for (int e = 0; e < 16; e++) M[e] += S.m[e] * w;
            }

            // Position: XNA row-major, row-vector semantics: v' = v * M,
            // translation lives in the LAST row (m[12..14]).
            float ox = M[0] * px + M[4] * py + M[8] * pz + M[12];
            float oy = M[1] * px + M[5] * py + M[9] * pz + M[13];
            float oz = M[2] * px + M[6] * py + M[10] * pz + M[14];
            // Normal: upper 3x3 of the same convention, normalized.
            float nx2 = M[0] * nx + M[4] * ny + M[8] * nz;
            float ny2 = M[1] * nx + M[5] * ny + M[9] * nz;
            float nz2 = M[2] * nx + M[6] * ny + M[10] * nz;
            float nl = std::sqrt(nx2 * nx2 + ny2 * ny2 + nz2 * nz2);
            if (nl > 1e-8f) { nx2 /= nl; ny2 /= nl; nz2 /= nl; }

            out[vi++] = ox; out[vi++] = oy; out[vi++] = oz;
            out[vi++] = nx2; out[vi++] = ny2; out[vi++] = nz2;
            out[vi++] = u; out[vi++] = tv;
            if (gp.skinOutStride == 36) {
                // Color: 4 raw bytes at offset 32, written as one punned float.
                uint8_t cb[4] = {c0, c1, c2, c3};
                uint32_t cv;
                std::memcpy(&cv, cb, 4);
                float cf;
                std::memcpy(&cf, &cv, 4);
                out[vi++] = cf;
            }
        }
        glBindBuffer(GL_ARRAY_BUFFER, gp.skinVbo);
        glBufferData(GL_ARRAY_BUFFER, ssize_t(out.size() * sizeof(float)), out.data(),
                     GL_DYNAMIC_DRAW);

        // Optional diagnostic: dump the CPU-side skinned bbox (CMZ_SKIN_DEBUG=1).
        if (std::getenv("CMZ_SKIN_DEBUG")) {
            static int dumpCount = 0;
            if (dumpCount < 3) {
                size_t fstep = size_t(gp.skinOutStride) / 4;
                float mnx = 1e9f, mny = 1e9f, mnz = 1e9f;
                float mxx = -1e9f, mxy = -1e9f, mxz = -1e9f;
                for (size_t f = 0; f + 2 < out.size(); f += fstep) {
                    mnx = std::min(mnx, out[f]); mxx = std::max(mxx, out[f]);
                    mny = std::min(mny, out[f + 1]); mxy = std::max(mxy, out[f + 1]);
                    mnz = std::min(mnz, out[f + 2]); mxz = std::max(mxz, out[f + 2]);
                }
                std::fprintf(stderr,
                             "[skin-dbg] verts=%d bbox x[%.3f,%.3f] y[%.3f,%.3f] z[%.3f,%.3f]\n",
                             gp.vertCount, mnx, mxx, mny, mxy, mnz, mxz);
                dumpCount++;
            }
        }
    }
}

void ModelRenderer::draw(const GpuModel& model, const float mvp[16], bool wireframe,
                         const std::vector<bool>& meshVisibility) {
    if (!program_ || model.parts.empty()) return;

    glUseProgram(program_);
    glUniformMatrix4fv(locMVP_, 1, GL_FALSE, mvp);
    glUniform3f(locLightDir_, 0.4f, 0.85f, 0.45f);
    glActiveTexture(GL_TEXTURE0);
    glUniform1i(locTex_, 0);
    if (wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_LINE);

    for (const GpuMeshPart& gp : model.parts) {
        if (gp.meshIndex >= 0 && (size_t)gp.meshIndex < meshVisibility.size() &&
            !meshVisibility[gp.meshIndex])
            continue;

        glBindVertexArray(gp.skinned ? gp.skinVao : gp.vao);
        glUniform1i(locUseTex_, gp.texture ? 1 : 0);
        glUniform1i(locUseVColor_, gp.useVertexColor ? 1 : 0);
        glUniform4f(locDiffuse_, gp.diffuseColor.x, gp.diffuseColor.y, gp.diffuseColor.z,
                    gp.diffuseColor.w);
        if (gp.texture) glBindTexture(GL_TEXTURE_2D, gp.texture);
        if (!gp.hasNormal && !gp.skinned) {
            // No normal attribute: disable and supply a constant up-facing
            // normal so lighting still works. (Skinned parts always emit a
            // normal slot in their dynamic buffer.)
            glDisableVertexAttribArray(1);
            glVertexAttrib3f(1, 0.0f, 1.0f, 0.0f);
        }
        glDrawElements(GL_TRIANGLES, gp.indexCount, gp.indexType,
                       (const void*)gp.indexByteOffset);
    }

    glBindVertexArray(0);
    if (wireframe) glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
}

}  // namespace cmz