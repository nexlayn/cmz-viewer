// Skybox implementation (see Skybox.h).
#define GL_GLEXT_PROTOTYPES
#include "viewer/Skybox.h"

#include <cstdio>
#include <filesystem>

#include "parsing/ModelLoader.h"

namespace cmz {
namespace fs = std::filesystem;

namespace {

const char* kSkyVertexShader = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;

uniform mat4 uViewRot;
uniform mat4 uProj;

out vec3 vDir;

void main() {
    vDir = aPos;
    vec4 p = uProj * uViewRot * vec4(aPos, 1.0);
    // Force the far plane (z = w) so the sky sits behind everything with a
    // LEQUAL depth test and never writes over geometry.
    gl_Position = p.xyww;
}
)GLSL";

const char* kSkyFragmentShader = R"GLSL(#version 330 core
in vec3 vDir;

uniform samplerCube uTex;

out vec4 FragColor;

void main() {
    FragColor = texture(uTex, normalize(vDir));
}
)GLSL";

// Unit cube, 36 vertices (12 triangles), positions only.
const float kCubeVerts[] = {
    // +X
     1, -1, -1,   1,  1, -1,   1,  1,  1,
     1, -1, -1,   1,  1,  1,   1, -1,  1,
    // -X
    -1, -1,  1,  -1,  1,  1,  -1,  1, -1,
    -1, -1,  1,  -1,  1, -1,  -1, -1, -1,
    // +Y
    -1,  1, -1,  -1,  1,  1,   1,  1,  1,
    -1,  1, -1,   1,  1,  1,   1,  1, -1,
    // -Y
    -1, -1,  1,  -1, -1, -1,   1, -1, -1,
    -1, -1,  1,   1, -1, -1,   1, -1,  1,
    // +Z
    -1, -1,  1,   1, -1,  1,   1,  1,  1,
    -1, -1,  1,   1,  1,  1,  -1,  1,  1,
    // -Z
     1, -1, -1,  -1, -1, -1,  -1,  1, -1,
     1, -1, -1,  -1,  1, -1,   1,  1, -1,
};

}  // namespace

bool Skybox::init() {
    auto compile = [](GLenum type, const char* src) -> GLuint {
        GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[2048];
            glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            std::fprintf(stderr, "[skybox] shader error:\n%s\n", log);
            glDeleteShader(s);
            return 0;
        }
        return s;
    };

    GLuint vs = compile(GL_VERTEX_SHADER, kSkyVertexShader);
    GLuint fs = compile(GL_FRAGMENT_SHADER, kSkyFragmentShader);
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
        std::fprintf(stderr, "[skybox] link error:\n%s\n", log);
        glDeleteProgram(program_);
        program_ = 0;
        return false;
    }
    locViewRot_ = glGetUniformLocation(program_, "uViewRot");
    locProj_ = glGetUniformLocation(program_, "uProj");
    locTex_ = glGetUniformLocation(program_, "uTex");

    glGenVertexArrays(1, &vao_);
    glGenBuffers(1, &vbo_);
    glBindVertexArray(vao_);
    glBindBuffer(GL_ARRAY_BUFFER, vbo_);
    glBufferData(GL_ARRAY_BUFFER, ssize_t(sizeof(kCubeVerts)), kCubeVerts, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 3 * sizeof(float), (void*)0);
    glBindVertexArray(0);
    return true;
}

void Skybox::shutdown() {
    if (vao_) glDeleteVertexArrays(1, &vao_);
    if (vbo_) glDeleteBuffers(1, &vbo_);
    vao_ = vbo_ = 0;
    if (program_) {
        glDeleteProgram(program_);
        program_ = 0;
    }
    // Cube textures live in the shared TextureCache; they are released there.
    assets_.clear();
    names_.clear();
    cubeIds_.clear();
    selected_ = -1;
}

void Skybox::loadFromDirectory(const std::string& dir, TextureCache& texCache) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) {
        std::fprintf(stderr, "[skybox] no sky directory at %s\n", dir.c_str());
        return;
    }
    int loaded = 0;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        std::error_code e2;
        if (!e.is_regular_file(e2) || e.path().extension() != ".xnb") continue;
        try {
            ParsedAsset a = loadAsset(e.path().string());
            if (!a.textureCube) continue;  // not a cube asset: skip
            GLuint id = texCache.getOrCreateCube(e.path().string(), *a.textureCube);
            if (!id) continue;  // unsupported format: skip
            names_.push_back(e.path().stem().string());
            cubeIds_.push_back(id);
            assets_.push_back(std::move(a));
            loaded++;
        } catch (const std::exception& ex) {
            std::fprintf(stderr, "[skybox] skipped %s: %s\n", e.path().string().c_str(),
                         ex.what());
        }
    }
    if (!names_.empty()) selected_ = 0;
    std::fprintf(stderr, "[skybox] loaded %d skybox(es) from %s\n", loaded, dir.c_str());

    // Debug: CMZ_SOLID_SKY=<RRGGBB> adds a synthetic solid-color cube so the
    // render path can be verified independently of texture decoding.
    if (const char* solid = std::getenv("CMZ_SOLID_SKY")) {
        unsigned v = 0;
        if (std::sscanf(solid, "%x", &v) == 1) {
            uint8_t px[4] = {uint8_t((v >> 16) & 0xFF), uint8_t((v >> 8) & 0xFF),
                             uint8_t(v & 0xFF), 255};
            GLuint id = 0;
            glGenTextures(1, &id);
            glBindTexture(GL_TEXTURE_CUBE_MAP, id);
            for (int face = 0; face < 6; face++)
                glTexImage2D(GLenum(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face), 0, GL_RGBA8, 1, 1,
                             0, GL_RGBA, GL_UNSIGNED_BYTE, px);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
            names_.push_back("solid");
            cubeIds_.push_back(id);
            assets_.emplace_back();  // keep index alignment; no parsed asset needed
            selected_ = (int)names_.size() - 1;
            std::fprintf(stderr, "[skybox] added solid debug sky %06x\n", v);
        }
    }
}

void Skybox::draw(const float viewRot[16], const float proj[16]) {
    if (!program_ || !valid()) return;
    glUseProgram(program_);
    glUniformMatrix4fv(locViewRot_, 1, GL_FALSE, viewRot);
    glUniformMatrix4fv(locProj_, 1, GL_FALSE, proj);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, cubeIds_[size_t(selected_)]);
    glUniform1i(locTex_, 0);

    // The cube sits exactly at the far plane (z = w). The default depth
    // function is GL_LESS, which would reject it against the cleared 1.0
    // depth buffer, so switch to LEQUAL for this draw and restore after.
    GLint prevFunc = GL_LESS;
    glGetIntegerv(GL_DEPTH_FUNC, &prevFunc);
    glDepthFunc(GL_LEQUAL);
    glDepthMask(GL_FALSE);
    glBindVertexArray(vao_);
    glDrawArrays(GL_TRIANGLES, 0, 36);
    glBindVertexArray(0);
    glDepthMask(GL_TRUE);
    glDepthFunc(GLenum(prevFunc));
}

}  // namespace cmz