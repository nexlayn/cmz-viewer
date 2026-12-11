// ModelRenderer implementation (see ModelRenderer.h).
#define GL_GLEXT_PROTOTYPES
#include "viewer/ModelRenderer.h"

#include <cstdio>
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
    for (auto& p : model.parts)
        if (p.vao) glDeleteVertexArrays(1, &p.vao);
    for (GLuint b : model.ownedBuffers) glDeleteBuffers(1, &b);
    model.parts.clear();
    model.ownedBuffers.clear();
}

void ModelRenderer::build(GpuModel& out, const ParsedAsset& asset,
                          const std::unordered_map<std::string, const Texture2D*>& textureIndex,
                          TextureCache& texCache) {
    if (!asset.model) return;
    const Model& m = *asset.model;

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

            // Texture: DNAEffect "DiffuseTexture" parameter -> texture asset.
            if (const Effect* eff = effectAt(part.effectIndex)) {
                for (const EffectParameterBinding& b : eff->parameters) {
                    if (b.name == "DiffuseTexture" && b.externalTexture) {
                        std::string key = resolveRefKey(asset.assetName, *b.externalTexture);
                        auto it = textureIndex.find(key);
                        if (it == textureIndex.end() || !it->second) {
                            std::fprintf(stderr, "[renderer] diffuse ref not in index: %s\n", key.c_str());
                        } else {
                            gp.texture = texCache.getOrCreate(key, *it->second);
                            if (!gp.texture)
                                std::fprintf(stderr, "[renderer] texture upload failed: %s (fmt %d)\n",
                                             key.c_str(), (int)it->second->format);
                        }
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

    size_t textured = 0;
    for (const auto& p : out.parts) if (p.texture) textured++;
    std::fprintf(stderr, "[renderer] built %d parts (%d textured)\n",
                 (int)out.parts.size(), (int)textured);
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

        glBindVertexArray(gp.vao);
        glUniform1i(locUseTex_, gp.texture ? 1 : 0);
        glUniform1i(locUseVColor_, gp.useVertexColor ? 1 : 0);
        glUniform4f(locDiffuse_, gp.diffuseColor.x, gp.diffuseColor.y, gp.diffuseColor.z,
                    gp.diffuseColor.w);
        if (gp.texture) glBindTexture(GL_TEXTURE_2D, gp.texture);
        if (!gp.hasNormal) {
            // No normal attribute: disable and supply a constant up-facing
            // normal so lighting still works.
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