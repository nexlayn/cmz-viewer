// ShadowMap implementation (see ShadowMap.h).
#define GL_GLEXT_PROTOTYPES
#include "viewer/ShadowMap.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace cmz {
namespace {

const char* kDepthVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
uniform mat4 uLightSpaceMVP;
void main() {
    gl_Position = uLightSpaceMVP * vec4(aPos, 1.0);
}
)GLSL";

const char* kDepthFragmentShader = R"GLSL(#version 330 core
void main() {
    // Depth-only pass: the depth buffer is written automatically.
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
        std::fprintf(stderr, "[shadow] shader error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

// Column-major ortho projection.
void ortho(float out[16], float l, float r, float b, float t, float n, float f) {
    std::fill_n(out, 16, 0.0f);
    out[0] = 2.0f / (r - l);
    out[5] = 2.0f / (t - b);
    out[10] = -2.0f / (f - n);
    out[12] = -(r + l) / (r - l);
    out[13] = -(t + b) / (t - b);
    out[14] = -(f + n) / (f - n);
    out[15] = 1.0f;
}

// Column-major look-at view matrix (same convention as Camera::viewMatrix).
// `up` is the desired up direction (must not be parallel to `front`).
void lookAt(float out[16], const float eye[3], const float front[3], const float up[3]) {
    float rx = front[1] * up[2] - front[2] * up[1];
    float ry = front[2] * up[0] - front[0] * up[2];
    float rz = front[0] * up[1] - front[1] * up[0];
    float rl = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rl < 1e-6f) { rx = 1.0f; ry = 0.0f; rz = 0.0f; rl = 1.0f; }
    rx /= rl; ry /= rl; rz /= rl;
    float ux = ry * front[2] - rz * front[1];
    float uy = rz * front[0] - rx * front[2];
    float uz = rx * front[1] - ry * front[0];
    out[0] = rx; out[1] = ux; out[2] = -front[0]; out[3] = 0.0f;
    out[4] = ry; out[5] = uy; out[6] = -front[1]; out[7] = 0.0f;
    out[8] = rz; out[9] = uz; out[10] = -front[2]; out[11] = 0.0f;
    out[12] = -(rx * eye[0] + ry * eye[1] + rz * eye[2]);
    out[13] = -(ux * eye[0] + uy * eye[1] + uz * eye[2]);
    out[14] = front[0] * eye[0] + front[1] * eye[1] + front[2] * eye[2];
    out[15] = 1.0f;
}

// Column-major matrix product a*b.
void mulMat4(float out[16], const float a[16], const float b[16]) {
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[k * 4 + j] * b[i * 4 + k];
            out[i * 4 + j] = s;
        }
}

}  // namespace

bool ShadowMap::init() {
    GLuint vs = compile(GL_VERTEX_SHADER, kDepthVertexShader);
    GLuint fs = compile(GL_FRAGMENT_SHADER, kDepthFragmentShader);
    if (!vs || !fs) return false;
    program_ = glCreateProgram();
    glAttachShader(program_, vs);
    glAttachShader(program_, fs);
    glLinkProgram(program_);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(program_, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[2048];
        glGetProgramInfoLog(program_, sizeof(log), nullptr, log);
        std::fprintf(stderr, "[shadow] link error:\n%s\n", log);
        glDeleteProgram(program_);
        program_ = 0;
        return false;
    }
    locLightSpaceMVP_ = glGetUniformLocation(program_, "uLightSpaceMVP");
    ensureFBO();
    return program_ != 0 && fbo_ != 0;
}

void ShadowMap::shutdown() {
    if (fbo_) glDeleteFramebuffers(1, &fbo_);
    if (depthTex_) glDeleteTextures(1, &depthTex_);
    if (program_) glDeleteProgram(program_);
    fbo_ = depthTex_ = program_ = 0;
    locLightSpaceMVP_ = -1;
}

void ShadowMap::ensureFBO() {
    if (!fbo_) glGenFramebuffers(1, &fbo_);
    if (!depthTex_) glGenTextures(1, &depthTex_);

    glBindTexture(GL_TEXTURE_2D, depthTex_);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, resolution_, resolution_, 0,
                 GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, depthTex_, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE)
        std::fprintf(stderr, "[shadow] FBO incomplete: 0x%x\n", status);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
}

void ShadowMap::setResolution(int res) {
    res = std::clamp(res, 256, 4096);
    if (res == resolution_) return;
    std::fprintf(stderr, "[shadow] resolution %d -> %d\n", resolution_, res);
    resolution_ = res;
    if (depthTex_) {
        glDeleteTextures(1, &depthTex_);
        depthTex_ = 0;
    }
    if (fbo_) {
        glDeleteFramebuffers(1, &fbo_);
        fbo_ = 0;
    }
    ensureFBO();
}

void ShadowMap::fitToModel(const GpuModel& model, const Vec3& lightDir) {
    // --- World-space AABB of all parts (skinned: current pose staging) ---
    float mnx = 1e30f, mny = 1e30f, mnz = 1e30f;
    float mxx = -1e30f, mxy = -1e30f, mxz = -1e30f;
    for (const GpuMeshPart& gp : model.parts) {
        if (gp.skinned && !gp.skinStaging.empty()) {
            const float fstep = float(gp.skinOutStride) / 4.0f;
            for (size_t f = 0; f + 2 < gp.skinStaging.size(); f += size_t(fstep)) {
                float x = gp.skinStaging[f], y = gp.skinStaging[f + 1], z = gp.skinStaging[f + 2];
                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                mny = std::min(mny, y); mxy = std::max(mxy, y);
                mnz = std::min(mnz, z); mxz = std::max(mxz, z);
            }
        } else if (gp.srcVB && gp.srcPosOff >= 0 && gp.srcStride > 0) {
            const std::vector<uint8_t>& src = gp.srcVB->data;
            for (int32_t v = 0; v < gp.vertCount; v++) {
                size_t base = size_t(gp.vertOffset + v) * size_t(gp.srcStride) + size_t(gp.srcPosOff);
                if (base + 12 > src.size()) break;
                float x, y, z;
                std::memcpy(&x, src.data() + base, 4);
                std::memcpy(&y, src.data() + base + 4, 4);
                std::memcpy(&z, src.data() + base + 8, 4);
                mnx = std::min(mnx, x); mxx = std::max(mxx, x);
                mny = std::min(mny, y); mxy = std::max(mxy, y);
                mnz = std::min(mnz, z); mxz = std::max(mxz, z);
            }
        }
    }
    if (mnx > mxx) {  // empty model: default unit sphere around the origin
        mnx = mny = mnz = -1.0f;
        mxx = mxy = mxz = 1.0f;
    }

    Vec3 center{(mnx + mxx) * 0.5f, (mny + mxy) * 0.5f, (mnz + mxz) * 0.5f};
    float radius = std::sqrt(std::pow((mxx - mnx) * 0.5f, 2) + std::pow((mxy - mny) * 0.5f, 2) +
                             std::pow((mxz - mnz) * 0.5f, 2));
    radius = std::max(radius, 0.1f);

    // --- Light view: eye offset along the light direction, looking at center
    Vec3 ld = lightDir;
    float ll = std::sqrt(ld.x * ld.x + ld.y * ld.y + ld.z * ld.z);
    if (ll < 1e-6f) ld = Vec3{0.4f, 0.85f, 0.45f}, ll = std::sqrt(0.4f * 0.4f + 0.85f * 0.85f + 0.45f * 0.45f);
    ld.x /= ll; ld.y /= ll; ld.z /= ll;

    float dist = radius * 2.0f + 1.0f;
    float eye[3] = {center.x + ld.x * dist, center.y + ld.y * dist, center.z + ld.z * dist};
    float front[3] = {-ld.x, -ld.y, -ld.z};
    // Up vector: pick one not parallel to the light direction.
    float upSrc[3] = {0.0f, 1.0f, 0.0f};
    if (std::fabs(ld.y) > 0.99f) { upSrc[0] = 0.0f; upSrc[1] = 0.0f; upSrc[2] = 1.0f; }
    // right = cross(front, upSrc), normalized (front is horizontal-ish here).
    float rx = front[1] * upSrc[2] - front[2] * upSrc[1];
    float ry = front[2] * upSrc[0] - front[0] * upSrc[2];
    float rz = front[0] * upSrc[1] - front[1] * upSrc[0];
    float rl = std::sqrt(rx * rx + ry * ry + rz * rz);
    if (rl < 1e-6f) { rx = 1; ry = rz = 0; rl = 1; }
    rx /= rl; ry /= rl; rz /= rl;
    float up[3] = {ry * front[2] - rz * front[1], rz * front[0] - rx * front[2],
                   rx * front[1] - ry * front[0]};

    float view[16];
    lookAt(view, eye, front, up);

    // --- Fit the ortho frustum to the AABB corners in light space ---
    float corners[8][3] = {
        {mnx, mny, mnz}, {mxx, mny, mnz}, {mnx, mxy, mnz}, {mxx, mxy, mnz},
        {mnx, mny, mxz}, {mxx, mny, mxz}, {mnx, mxy, mxz}, {mxx, mxy, mxz},
    };
    float lx0 = 1e30f, lx1 = -1e30f, ly0 = 1e30f, ly1 = -1e30f;
    float lz0 = 1e30f, lz1 = -1e30f;
    for (auto& c : corners) {
        float vx = view[0] * c[0] + view[4] * c[1] + view[8] * c[2] + view[12];
        float vy = view[1] * c[0] + view[5] * c[1] + view[9] * c[2] + view[13];
        float vz = view[2] * c[0] + view[6] * c[1] + view[10] * c[2] + view[14];
        lx0 = std::min(lx0, vx); lx1 = std::max(lx1, vx);
        ly0 = std::min(ly0, vy); ly1 = std::max(ly1, vy);
        lz0 = std::min(lz0, vz); lz1 = std::max(lz1, vz);
    }
    float margin = radius * 0.1f + 0.05f;
    lx0 -= margin; lx1 += margin; ly0 -= margin; ly1 += margin;
    // View-space z is negative in front of the camera; use absolute values.
    float nearZ = std::max(-lz1 - margin, 0.05f);
    float farZ = -lz0 + margin;

    float proj[16];
    ortho(proj, lx0, lx1, ly0, ly1, nearZ, farZ);
    mulMat4(lightSpace_, proj, view);

    lightCenter_ = center;
    lightRadius_ = radius;
}

void ShadowMap::renderDepth(const GpuModel& model) {
    if (!program_ || !fbo_ || model.parts.empty()) return;

    GLint prevVp[4];
    glGetIntegerv(GL_VIEWPORT, prevVp);

    glBindFramebuffer(GL_FRAMEBUFFER, fbo_);
    glViewport(0, 0, resolution_, resolution_);
    glClearDepth(1.0);
    glClear(GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LESS);
    glDepthMask(GL_TRUE);

    glUseProgram(program_);
    glUniformMatrix4fv(locLightSpaceMVP_, 1, GL_FALSE, lightSpace_);

    for (const GpuMeshPart& gp : model.parts) {
        glBindVertexArray(gp.skinned ? gp.skinVao : gp.vao);
        glDrawElements(GL_TRIANGLES, gp.indexCount, gp.indexType,
                       (const void*)gp.indexByteOffset);
    }
    glBindVertexArray(0);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(prevVp[0], prevVp[1], prevVp[2], prevVp[3]);
}

}  // namespace cmz