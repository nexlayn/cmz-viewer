// cmz_viewer - native Linux OpenGL model viewer for CastleMiner Z assets.
//
// Phase 1: window + ImGui + orbit camera + grid/axes + asset browser +
// stats panel. Mesh rendering is added on top of this scaffold.
#define GL_GLEXT_PROTOTYPES

#include <GL/glcorearb.h>

#include <imgui.h>
#include <imgui_internal.h>  // DockBuilder API (docking layout)
#include "backends/imgui_impl_glfw.h"
#include "backends/imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>

#include "parsing/ModelLoader.h"
#include "viewer/Camera.h"
#include "viewer/ModelRenderer.h"
#include "viewer/ShadowMap.h"
#include "viewer/Skybox.h"
#include "viewer/SkinnedAnimator.h"
#include "viewer/TextureCache.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <vector>

#include <zlib.h>

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Viewer state
// ---------------------------------------------------------------------------

struct ViewerState {
    // Currently loaded asset
    std::string assetPath;   // empty until something is loaded
    cmz::ParsedAsset asset;
    std::string loadError;

    // Full dependency tree of the loaded asset (kept alive so textureIndex
    // pointers stay valid) and a canonical-path -> Texture2D index built
    // from it.
    std::vector<cmz::ParsedAsset> tree;
    std::unordered_map<std::string, const cmz::Texture2D*> textureIndex;

    // GPU-side model
    cmz::TextureCache texCache;
    cmz::ModelRenderer renderer;
    cmz::GpuModel gpuModel;

    // Skybox (original TextureCube sky assets, when available)
    cmz::Skybox skybox;

    // Directional shadow mapping (depth pass + PCF in the main shader)
    cmz::ShadowMap shadows;
    bool shadowFitPending = false;  // refit frustum after load / light change

    // Per-frame lighting/shading state (UI-controlled; see Rendering panel)
    cmz::RenderSettings render;

    // Animation playback (skinned models only)
    cmz::SkinnedAnimator animator;

    // File browser
    std::string browseDir;
    std::string pendingPath;  // path typed into the location field

    // Display options
    bool showGrid = true;
    bool showAxes = true;
    bool wireframe = false;
    bool vsync = true;
    std::vector<bool> meshVisible;  // per-mesh visibility (models)

    // Frame statistics (recomputed once per second)
    float fps = 0.0f;
    float frameMs = 0.0f;

    cmz::Camera camera;
};

ViewerState gState;
GLFWwindow* gWin = nullptr;  // for runtime glfwSwapInterval changes

// GL resources for the debug overlay (grid + axes)
struct DebugOverlay {
    GLuint vao = 0, vbo = 0;
    GLsizei vertexCount = 0;
    GLuint program = 0;   // simple unlit colored-line shader
    GLint locMVP = -1;
};
DebugOverlay gDebug;

// ---------------------------------------------------------------------------
// Game-root / content-dir discovery
// ---------------------------------------------------------------------------
fs::path exeDir() {
    std::error_code ec;
    fs::path p = fs::canonical("/proc/self/exe", ec);
    if (ec) return fs::current_path();
    return p.parent_path();
}

// The viewer lives in <game>/cmz-viewer/build; walk up to find Content/.
fs::path findContentDir() {
    fs::path dir = exeDir();
    for (int i = 0; i < 6 && !dir.empty(); i++, dir = dir.parent_path()) {
        fs::path content = dir / "Content";
        std::error_code ec;
        if (fs::is_directory(content, ec)) return content;
    }
    return {};
}

// ---------------------------------------------------------------------------
// Asset loading
// ---------------------------------------------------------------------------
void frameOnAsset() {
    auto& a = gState.asset;
    if (a.model) {
        // Frame the union of all mesh bounding spheres.
        float cx = 0, cy = 0, cz = 0, maxR = 0;
        int n = 0;
        for (const auto& m : a.model->meshes) {
            cx += m.boundingSphere.center.x;
            cy += m.boundingSphere.center.y;
            cz += m.boundingSphere.center.z;
            maxR = std::max(maxR, m.boundingSphere.radius);
            n++;
        }
        if (n > 0) {
            float center[3] = {cx / n, cy / n, cz / n};
            gState.camera.frameSphere(center, std::max(maxR, 0.05f));
        }
        gState.meshVisible.assign(a.model->meshes.size(), true);
    } else if (a.texture) {
        gState.camera.target[0] = gState.camera.target[1] = gState.camera.target[2] = 0;
        gState.camera.distance = 3.0f;
    }
}

// Rebuilds the GPU model + texture index from the current load tree.
void rebuildGpuModel() {
    gState.textureIndex.clear();
    for (const auto& a : gState.tree) {
        if (a.texture) {
            std::error_code ec;
            fs::path canon = fs::weakly_canonical(a.assetName, ec);
            gState.textureIndex[ec ? a.assetName : canon.string()] = &*a.texture;
        }
    }
    gState.renderer.clear(gState.gpuModel);
    gState.animator.clear();
    if (gState.asset.model) {
        gState.renderer.build(gState.gpuModel, gState.asset, gState.textureIndex, gState.texCache);
        gState.animator.setup(*gState.asset.model);
        // The shadow frustum is fitted from the *current pose*, which only
        // exists after the first skin update — defer to the render loop.
        gState.shadowFitPending = true;
        if (std::getenv("CMZ_MAT_DEBUG")) {
            for (size_t i = 0; i < gState.gpuModel.parts.size(); i++) {
                const cmz::GpuMeshPart& gp = gState.gpuModel.parts[i];
                std::fprintf(stderr,
                             "[mat-dbg] part %zu: tex=%s %dx%d fmt=%d normal=%s "
                             "metal=%.2f rough=%.2f specStr=%.2f bump=%.2f\n",
                             i, gp.texName.empty() ? "-" : gp.texName.c_str(), gp.texW, gp.texH,
                             gp.texFormat, gp.normalName.empty() ? "-" : gp.normalName.c_str(),
                             gp.mat.metallic, gp.mat.roughness, gp.mat.specularStrength,
                             gp.mat.bumpScale);
            }
        }
    }
}

void loadAssetFile(const fs::path& p) {
    gState.loadError.clear();
    try {
        std::vector<cmz::ParsedAsset> tree = cmz::loadAssetTree(p.string());
        if (tree.empty()) throw cmz::XnbException("asset tree is empty");
        gState.tree = std::move(tree);
        // Dependency order: referenced assets first, the opened asset last.
        gState.asset = gState.tree.back();
        gState.assetPath = p.string();
        rebuildGpuModel();
        frameOnAsset();
        std::fprintf(stderr, "[viewer] loaded %s (%d assets in tree)\n",
                     p.string().c_str(), (int)gState.tree.size());
    } catch (const std::exception& e) {
        gState.loadError = e.what();
        gState.assetPath.clear();
        gState.tree.clear();
        gState.textureIndex.clear();
        gState.renderer.clear(gState.gpuModel);
        std::fprintf(stderr, "[viewer] load failed: %s\n", e.what());
    }
}

// ---------------------------------------------------------------------------
// Debug overlay: grid + axes (colored lines)
// ---------------------------------------------------------------------------
GLuint compileShader(GLenum type, const char* src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), nullptr, log);
        std::fprintf(stderr, "shader compile error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

bool initDebugOverlay() {
    static const char* vs = R"GLSL(#version 330 core
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aColor;
uniform mat4 uMVP;
out vec3 vColor;
void main() {
    gl_Position = uMVP * vec4(aPos, 1.0);
    vColor = aColor;
}
)GLSL";
    static const char* fsSrc = R"GLSL(#version 330 core
in vec3 vColor;
out vec4 FragColor;
void main() {
    FragColor = vec4(vColor, 1.0);
}
)GLSL";

    GLuint vsO = compileShader(GL_VERTEX_SHADER, vs);
    GLuint fsO = compileShader(GL_FRAGMENT_SHADER, fsSrc);
    if (!vsO || !fsO) return false;
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vsO);
    glAttachShader(prog, fsO);
    glLinkProgram(prog);
    glDeleteShader(vsO);
    glDeleteShader(fsO);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        std::fprintf(stderr, "program link error:\n%s\n", log);
        glDeleteProgram(prog);
        return false;
    }
    gDebug.program = prog;
    gDebug.locMVP = glGetUniformLocation(prog, "uMVP");

    // Build grid + axis geometry: position + color per vertex.
    std::vector<float> verts;
    auto line = [&](float x0, float y0, float z0, float x1, float y1, float z1,
                    float r, float g, float b) {
        verts.insert(verts.end(), {x0, y0, z0, r, g, b, x1, y1, z1, r, g, b});
    };

    const float gridHalf = 20.0f;   // grid extends -20..20 units
    const float step = 1.0f;
    const float minor[3] = {0.16f, 0.16f, 0.18f};
    const float major[3] = {0.30f, 0.30f, 0.34f};
    for (float v = -gridHalf; v <= gridHalf + 0.5f; v += step) {
        const float* c = (std::fmod(v, 5.0f) < 0.5f && std::fmod(v, 5.0f) > -0.5f) ? major : minor;
        line(v, 0, -gridHalf, v, 0, gridHalf, c[0], c[1], c[2]);
        line(-gridHalf, 0, v, gridHalf, 0, v, c[0], c[1], c[2]);
    }
    // Axes (drawn over the grid).
    line(0, 0, 0, gridHalf, 0, 0, 0.9f, 0.25f, 0.25f);   // X red
    line(0, 0, 0, 0, gridHalf, 0, 0.25f, 0.9f, 0.25f);   // Y green
    line(0, 0, 0, 0, 0, gridHalf, 0.3f, 0.5f, 0.95f);    // Z blue

    glGenVertexArrays(1, &gDebug.vao);
    glGenBuffers(1, &gDebug.vbo);
    glBindVertexArray(gDebug.vao);
    glBindBuffer(GL_ARRAY_BUFFER, gDebug.vbo);
    glBufferData(GL_ARRAY_BUFFER, ssize_t(verts.size() * sizeof(float)), verts.data(), GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 6 * sizeof(float), (void*)(3 * sizeof(float)));
    glBindVertexArray(0);
    gDebug.vertexCount = GLsizei(verts.size() / 6);
    return true;
}

// ---------------------------------------------------------------------------
// UI panels
// ---------------------------------------------------------------------------
// Dock node IDs for the engine-style layout (valid from the first frame on).
static ImGuiID gDockLeft = 0;     // Inspector
static ImGuiID gDockRight = 0;    // Rendering / Animation / Display (tabs)
static ImGuiID gDockBottom = 0;   // Asset Browser
static ImGuiID gDockCenter = 0;   // Viewport (passthrough node, never drawn)

// Set right after a layout reset: for the next couple of frames the panels
// rebind their dock nodes with ImGuiCond_Always so they follow the freshly
// rebuilt node IDs instead of staying where the old layout left them.
static int gForceRedockFrames = 0;
static bool gResetLayoutRequested = false;

// Bind the current window to a dock node (see above rebind semantics).
static void dockBind(ImGuiID id) {
    if (id == 0) return;
    ImGui::SetNextWindowDockID(id,
                               gForceRedockFrames > 0 ? ImGuiCond_Always
                                                      : ImGuiCond_Once);
}

void drawBrowserPanel() {
    dockBind(gDockBottom);
    ImGui::Begin("Asset Browser");

    // Location field (fixed buffer; browseDir is the authoritative state)
    static char pathBuf[1024] = {0};
    static bool pathBufDirty = true;
    if (pathBufDirty) {
        std::snprintf(pathBuf, sizeof(pathBuf), "%s", gState.browseDir.c_str());
        pathBufDirty = false;
    }
    bool applyPath = false;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::InputText("##path", pathBuf, sizeof(pathBuf),
                         ImGuiInputTextFlags_EnterReturnsTrue))
        applyPath = true;
    ImGui::SetNextItemWidth(-1);
    if (ImGui::Button("Go")) applyPath = true;
    if (applyPath) {
        std::error_code ec;
        if (fs::is_directory(pathBuf, ec)) gState.browseDir = pathBuf;
    }
    ImGui::SameLine();
    if (ImGui::Button("Up")) {
        std::error_code ec;
        fs::path p(gState.browseDir);
        if (p.has_parent_path() && p.parent_path() != p) gState.browseDir = p.parent_path().string();
        pathBufDirty = true;
    }

    ImGui::Separator();

    // Directory listing
    std::vector<fs::path> dirs, files;
    {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(gState.browseDir, ec)) {
            std::error_code e2;
            if (e.is_directory(e2)) dirs.push_back(e.path());
            else if (e.path().extension() == ".xnb") files.push_back(e.path());
        }
    }
    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());

    ImGui::BeginChild("listing", ImVec2(0, 0), true);
    for (const auto& d : dirs) {
        std::string label = d.filename().string() + "/";
        if (ImGui::Selectable(label.c_str(), false)) {
            // single click selects; double click enters
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            gState.browseDir = d.string();
            pathBufDirty = true;
        }
    }
    for (const auto& f : files) {
        std::string label = f.filename().string();
        bool selected = (f.string() == gState.assetPath);
        if (ImGui::Selectable(label.c_str(), selected)) {
            // handled on double click below
        }
        if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(0)) {
            loadAssetFile(f);
        }
    }
    ImGui::EndChild();

    if (!gState.loadError.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.4f, 0.4f, 1.0f));
        ImGui::TextWrapped("%s", gState.loadError.c_str());
        ImGui::PopStyleColor();
    }

    ImGui::End();
}

void drawStatsPanel() {
    dockBind(gDockLeft);
    ImGui::Begin("Inspector");
    if (gState.assetPath.empty()) {
        ImGui::TextDisabled("No asset loaded. Double-click a .xnb file.");
        ImGui::End();
        return;
    }

    ImGui::Text("%s", fs::path(gState.assetPath).filename().string().c_str());
    ImGui::TextDisabled("%s", gState.assetPath.c_str());
    ImGui::Separator();

    const auto& a = gState.asset;
    if (a.model) {
        const auto& m = *a.model;
        size_t tris = 0, verts = 0;
        for (const auto& mesh : m.meshes)
            for (const auto& p : mesh.parts) {
                tris += size_t(p.primitiveCount);
                verts += size_t(p.numVertices);
            }
        ImGui::Text("Bones: %d", (int)m.bones.size());
        ImGui::Text("Meshes: %d", (int)m.meshes.size());
        ImGui::Text("Vertices: %zu", verts);
        ImGui::Text("Triangles: %zu", tris);
        if (m.skin) {
            ImGui::Text("Skin: %d clips, %d bones", (int)m.skin->clips.size(),
                        m.skin->skeleton ? (int)m.skin->skeleton->bones.size() : 0);
        }
        ImGui::Separator();
        if (!m.meshes.empty()) {
            ImGui::Text("Mesh visibility:");
            for (size_t i = 0; i < m.meshes.size(); i++) {
                std::string label = m.meshes[i].name.empty()
                                        ? ("mesh " + std::to_string(i))
                                        : m.meshes[i].name;
                bool vis = gState.meshVisible[i];
                if (ImGui::Checkbox(label.c_str(), &vis)) gState.meshVisible[i] = vis;
            }
        }
    } else if (a.texture) {
        ImGui::Text("Texture2D: %d x %d", a.texture->width, a.texture->height);
        ImGui::Text("Format: %d", (int)a.texture->format);
        ImGui::Text("Mip levels: %d", (int)a.texture->levels.size());
    } else if (a.textureCube) {
        ImGui::Text("TextureCube: %d, levels %d", a.textureCube->size, a.textureCube->levels);
    } else if (a.font) {
        ImGui::Text("SpriteFont: %d glyphs", (int)a.font->glyphs.size());
    } else if (a.particleEffect) {
        ImGui::Text("ParticleEffect: '%s'", a.particleEffect->textureAssetRef.c_str());
    } else if (a.spriteManager) {
        ImGui::Text("SpriteManager: %d sprites", (int)a.spriteManager->sprites.size());
    } else if (a.effect) {
        ImGui::Text("Effect: %d bytes bytecode", (int)a.effect->bytecode.size());
    } else {
        ImGui::TextDisabled("Asset type not visualized yet: %s",
                            a.readerType.substr(0, a.readerType.find(',')).c_str());
    }

    ImGui::Separator();
    ImGui::Text("Shared resources: %d", (int)a.sharedResources.size());
    ImGui::Text("External refs: %d", (int)a.externalReferences.size());

    ImGui::End();
}

void drawOptionsPanel() {
    dockBind(gDockRight);
    ImGui::Begin("Display");
    ImGui::Checkbox("Grid", &gState.showGrid);
    ImGui::Checkbox("Axes", &gState.showAxes);
    ImGui::Checkbox("Wireframe", &gState.wireframe);
    if (ImGui::Checkbox("VSync", &gState.vsync) && gWin)
        glfwSwapInterval(gState.vsync ? 1 : 0);
    ImGui::Separator();
    ImGui::Text("FPS: %.0f  (%.2f ms/frame)", gState.fps, gState.frameMs);
    ImGui::Separator();
    if (ImGui::Button("Reset Layout")) gResetLayoutRequested = true;
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("Snap all panels back to the default docked layout");
    ImGui::End();
}

void drawAnimationPanel() {
    if (!gState.animator.valid()) return;
    dockBind(gDockRight);
    ImGui::Begin("Animation");
    if (!gState.animator.clips().empty()) {
        // Clip selector.
        int cur = gState.animator.clipIndex();
        const char* preview = (cur >= 0) ? gState.animator.clips()[cur].first.c_str() : "-";
        if (ImGui::BeginCombo("Clip", preview)) {
            for (size_t i = 0; i < gState.animator.clips().size(); i++) {
                bool selected = (int(i) == cur);
                if (ImGui::Selectable(gState.animator.clips()[i].first.c_str(), selected))
                    gState.animator.setClipIndex(int(i));
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }

        if (ImGui::Button(gState.animator.playing() ? "Pause" : "Play"))
            gState.animator.setPlaying(!gState.animator.playing());
        ImGui::SameLine();
        if (ImGui::Button("Restart")) {
            gState.animator.setTime(0.0);
            gState.animator.setPlaying(true);
        }
        bool loop = gState.animator.loop();
        if (ImGui::Checkbox("Loop", &loop)) gState.animator.setLoop(loop);
        float speed = gState.animator.speed();
        if (ImGui::SliderFloat("Speed", &speed, 0.05f, 3.0f, "%.2fx"))
            gState.animator.setSpeed(speed);
        double t = gState.animator.time();
        double tMin = 0.0, tMax = gState.animator.duration();
        if (ImGui::SliderScalar("Time", ImGuiDataType_Double, &t, &tMin, &tMax, "%.3f s"))
            gState.animator.setTime(t);
        ImGui::TextDisabled("duration: %.3f s", gState.animator.duration());
    } else {
        ImGui::TextDisabled("No animation clips.");
    }
    ImGui::End();
}

// Short display name for a SurfaceFormat enum value.
const char* surfaceFormatName(int32_t f) {
    switch (f) {
        case 0: return "Color";
        case 1: return "Bgr565";
        case 2: return "Bgra5551";
        case 3: return "Bgra4444";
        case 4: return "DXT1";
        case 5: return "DXT3";
        case 6: return "DXT5";
        case 7: return "NormalizedByte2";
        case 8: return "NormalizedByte4";
        case 9: return "Rgba1010102";
        case 10: return "Rg32";
        case 11: return "Rgba64";
        case 12: return "Alpha8";
        case 13: return "Single";
        case 14: return "Vector2";
        case 15: return "Vector4";
        case 16: return "HalfSingle";
        case 17: return "HalfVector2";
        case 18: return "HalfVector4";
        case 20: return "Bgr32";
        case 21: return "Bgra32";
        case 30: return "ColorSRgb";
        case 31: return "Bgr32SRgb";
        case 32: return "Bgra32SRgb";
        case 33: return "DXT1sRGB";
        case 34: return "DXT3sRGB";
        case 35: return "DXT5sRGB";
        default: return "?";
    }
}

// Filename part of a resolved texture asset key.
std::string textureBaseName(const std::string& key) {
    std::error_code ec;
    return fs::path(key).filename().string();
}

void drawRenderingPanel() {
    dockBind(gDockRight);
    ImGui::Begin("Rendering");

    // --- Shading mode ---
    ImGui::Checkbox("PBR shading", &gState.render.pbr);
    if (gState.render.pbr)
        ImGui::Checkbox("Normal-map debug view", &gState.render.normalMapViz);
    else
        gState.render.normalMapViz = false;

    // --- Directional light ---
    ImGui::Separator();
    ImGui::Text("Light");
    {
        cmz::Vec3& ld = gState.render.lightDir;
        if (ImGui::DragFloat3("Direction", &ld.x, 0.01f, -1.0f, 1.0f)) {
            // Keep the direction normalized and refit the shadow frustum.
            float len = std::sqrt(ld.x * ld.x + ld.y * ld.y + ld.z * ld.z);
            if (len > 1e-6f) { ld.x /= len; ld.y /= len; ld.z /= len; }
            gState.shadowFitPending = true;
        }
        ImGui::ColorEdit3("Color", &gState.render.lightColor.x);
        ImGui::SliderFloat("Intensity", &gState.render.lightIntensity, 0.0f, 8.0f, "%.2f");
    }

    // --- Ambient ---
    ImGui::Separator();
    ImGui::Text("Ambient");
    ImGui::ColorEdit3("Color", &gState.render.ambientColor.x);
    ImGui::SliderFloat("Intensity", &gState.render.ambientIntensity, 0.0f, 2.0f, "%.2f");

    // --- Shadows ---
    ImGui::Separator();
    {
        bool sh = gState.shadows.enabled();
        if (ImGui::Checkbox("Shadows", &sh)) gState.shadows.setEnabled(sh);
        if (gState.shadows.enabled()) {
            int res = gState.shadows.resolution();
            if (ImGui::SliderInt("Shadow res", &res, 256, 4096, "%d"))
                gState.shadows.setResolution(res);
        }
        ImGui::TextDisabled("PCF-filtered depth map, fitted to the model");
    }

    // --- Skybox ---
    ImGui::Separator();
    if (gState.skybox.names().empty()) {
        ImGui::TextDisabled("No skybox assets found.");
    } else {
        const char* preview = gState.skybox.valid()
                                  ? gState.skybox.names()[size_t(gState.skybox.selected())].c_str()
                                  : "None";
        if (ImGui::BeginCombo("Skybox", preview)) {
            if (ImGui::Selectable("None", gState.skybox.selected() < 0))
                gState.skybox.setSelected(-1);
            for (size_t i = 0; i < gState.skybox.names().size(); i++) {
                bool selected = (int(i) == gState.skybox.selected());
                if (ImGui::Selectable(gState.skybox.names()[i].c_str(), selected))
                    gState.skybox.setSelected(int(i));
                if (selected) ImGui::SetItemDefaultFocus();
            }
            ImGui::EndCombo();
        }
    }

    // --- Material / texture inspection ---
    if (!gState.gpuModel.parts.empty()) {
        ImGui::Separator();
        if (ImGui::TreeNode("Materials")) {
            for (size_t i = 0; i < gState.gpuModel.parts.size(); i++) {
                const cmz::GpuMeshPart& gp = gState.gpuModel.parts[i];
                char label[64];
                std::snprintf(label, sizeof(label), "Part %zu (mesh %d)", i, gp.meshIndex);
                if (!ImGui::TreeNode(label)) continue;
                if (!gp.texName.empty()) {
                    ImGui::Text("Diffuse: %s", textureBaseName(gp.texName).c_str());
                    ImGui::Text("  %dx%d, %s", gp.texW, gp.texH,
                                surfaceFormatName(gp.texFormat));
                } else {
                    ImGui::TextDisabled("Diffuse: none (vertex color / tint only)");
                }
                if (!gp.normalName.empty())
                    ImGui::Text("Normal: %s", textureBaseName(gp.normalName).c_str());
                ImGui::Text("Metallic %.2f   Roughness %.2f", gp.mat.metallic, gp.mat.roughness);
                ImGui::Text("SpecStr %.2f   Bump %.2f", gp.mat.specularStrength,
                            gp.mat.bumpScale);
                ImGui::Text("Emissive (%.2f, %.2f, %.2f)", gp.mat.emissive.x, gp.mat.emissive.y,
                            gp.mat.emissive.z);
                ImGui::Text("Tint (%.2f, %.2f, %.2f) a=%.2f", gp.diffuseColor.x,
                            gp.diffuseColor.y, gp.diffuseColor.z, gp.diffuseColor.w);
                ImGui::TreePop();
            }
            ImGui::TreePop();
        }
    }

    ImGui::End();
}

// Engine-style docked layout, built once on the first frame:
//   - left:   Inspector (asset/model properties)
//   - right:  Rendering, Animation, Display (tabbed; splittable by the user)
//   - bottom: Asset Browser (project explorer, full width)
//   - center: 3D viewport (passthrough node, nothing docked into it)
// Diagnostic dump of the dock layout (CMZ_UI_DEBUG / CMZ_UI_LIVE_DEBUG).
void dumpUILayout() {
    ImGuiViewport* dvp = ImGui::GetMainViewport();
    std::fprintf(stderr, "[ui-dbg] frame=%d viewport %.0fx%.0f workpos=(%.0f,%.0f)\n",
                 ImGui::GetFrameCount(),
                 dvp->Size.x, dvp->Size.y, dvp->WorkPos.x, dvp->WorkPos.y);
    struct { const char* name; ImGuiID id; } nodes[] = {
        {"left", gDockLeft}, {"right", gDockRight}, {"bottom", gDockBottom},
        {"center", gDockCenter}};
    for (auto& nd : nodes) {
        if (ImGuiDockNode* n = ImGui::DockBuilderGetNode(nd.id))
            std::fprintf(stderr, "[ui-dbg] node %-6s pos=(%.0f,%.0f) size=(%.0f,%.0f)\n",
                         nd.name, n->Pos.x, n->Pos.y, n->Size.x, n->Size.y);
    }
    const char* names[] = {"Inspector", "Asset Browser", "Display",
                           "Animation", "Rendering"};
    for (const char* n : names) {
        if (ImGuiWindow* w = ImGui::FindWindowByName(n))
            std::fprintf(stderr, "[ui-dbg] %-13s pos=(%.0f,%.0f) size=(%.0f,%.0f) "
                                 "docked=%u\n",
                         n, w->Pos.x, w->Pos.y, w->Size.x, w->Size.y, w->DockId);
    }
}

// Build the engine-style dock layout: bottom strip full width, inspector
// left, tool panels right, central passthrough node for the 3D viewport.
static void buildDockLayout(ImGuiID dockspace, ImGuiViewport* vp) {
    ImGui::DockBuilderRemoveNode(dockspace);
    ImGui::DockBuilderAddNode(dockspace,
                              ImGuiDockNodeFlags_DockSpace |
                                  ImGuiDockNodeFlags_PassthruCentralNode);
    ImGui::DockBuilderSetNodePos(dockspace, vp->WorkPos);
    ImGui::DockBuilderSetNodeSize(dockspace, vp->WorkSize);

    ImGuiID rest;
    // Bottom strip first: the explorer spans the full width, then the
    // remaining area splits into the inspector (left) and tool panels
    // (right), leaving a passthrough central node for the viewport.
    ImGui::DockBuilderSplitNode(dockspace, ImGuiDir_Down, 0.28f, &gDockBottom, &rest);
    ImGuiID left, rest2;
    ImGui::DockBuilderSplitNode(rest, ImGuiDir_Left, 0.20f, &left, &rest2);
    ImGuiID right, center;
    ImGui::DockBuilderSplitNode(rest2, ImGuiDir_Right, 0.26f, &right, &center);
    gDockLeft = left;
    gDockRight = right;
    gDockCenter = center;
    ImGui::DockBuilderFinish(dockspace);
}

void drawUI(const float mvp[16]) {
    ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGuiID dockspace = ImGui::GetID("MainDockSpace");

    // Build the layout once the window has reached a sensible size and that
    // size has held steady for a frame. The window manager may resize the
    // window during startup; building from a transient size leaves the
    // splits distorted. A fallback timer guarantees the layout appears even
    // if the size keeps changing.
    static bool layoutBuilt = false;
    static ImVec2 lastVpSize(-1.0f, -1.0f);
    static int startupFrames = 0;
    startupFrames++;

    if (gResetLayoutRequested) {
        gResetLayoutRequested = false;
        layoutBuilt = false;
        gDockLeft = gDockRight = gDockBottom = gDockCenter = 0;
        gForceRedockFrames = 2;
    }
    // Diagnostic trigger: force one reset a few frames after the initial
    // build so the re-dock path can be exercised under CMZ_UI_LIVE_DEBUG.
    if (std::getenv("CMZ_UI_TEST_RESET") && layoutBuilt && startupFrames == 8)
        gResetLayoutRequested = true;
    const bool sized = vp->WorkSize.x >= 320.0f && vp->WorkSize.y >= 240.0f;
    const bool stable = lastVpSize.x == vp->WorkSize.x &&
                        lastVpSize.y == vp->WorkSize.y;
    if (sized && !layoutBuilt && (stable || startupFrames > 60)) {
        buildDockLayout(dockspace, vp);
        layoutBuilt = true;
    }
    lastVpSize = vp->WorkSize;
    if (gForceRedockFrames > 0) gForceRedockFrames--;

    // Wait for the layout before creating any panels: windows must be born
    // docked into the final layout. Re-docking an already-created window
    // mid-frame leaves it invisible for a few frames while the dock node
    // settles.
    if (!layoutBuilt) return;

    // Submit the dockspace over the whole viewport (the builder nodes above
    // keep their geometry; the root node follows the viewport).
    ImGui::DockSpaceOverViewport(dockspace, vp, ImGuiDockNodeFlags_PassthruCentralNode);

    // Make the viewport explicit: a thin border around the central node
    // through which the 3D scene shows.
    if (ImGuiDockNode* c = ImGui::DockBuilderGetNode(gDockCenter)) {
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        const ImVec2 tl = c->Pos;
        const ImVec2 br(c->Pos.x + c->Size.x, c->Pos.y + c->Size.y);
        bg->AddRect(tl, br, IM_COL32(90, 140, 210, 120), 0.0f, 0, 1.5f);
    }

    drawStatsPanel();       // Inspector  -> left
    drawBrowserPanel();     // Explorer   -> bottom
    drawOptionsPanel();     // Display    -> right
    drawAnimationPanel();   // Animation  -> right
    drawRenderingPanel();   // Rendering  -> right
}

// ---------------------------------------------------------------------------
// Input
// ---------------------------------------------------------------------------
void handleInput(GLFWwindow* win) {
    ImGuiIO& io = ImGui::GetIO();
    static double lastX = 0, lastY = 0;
    static bool haveLast = false;

    double mx, my;
    glfwGetCursorPos(win, &mx, &my);

    if (!io.WantCaptureMouse) {
        bool lb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS;
        bool rb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_RIGHT) == GLFW_PRESS;
        bool mb = glfwGetMouseButton(win, GLFW_MOUSE_BUTTON_MIDDLE) == GLFW_PRESS;

        if (haveLast) {
            float dx = float(mx - lastX), dy = float(my - lastY);
            // Horizontal orbit is inverted (X axis) to match the expected drag direction.
            if (lb) gState.camera.orbit(-dx, dy, 0.25f);
            if (rb || mb) gState.camera.pan(dx, dy, io.DisplaySize.y);
        }
        if (io.MouseWheel != 0.0f) gState.camera.zoom(io.MouseWheel);

        if (!lb && !rb && !mb) haveLast = false;
    }
    lastX = mx; lastY = my; haveLast = true;
}

// ---------------------------------------------------------------------------
// Minimal PNG writer (for the --screenshot verification mode)
// ---------------------------------------------------------------------------
bool writePng(const char* path, int w, int h, const std::vector<uint8_t>& rgbaBottomUp) {
    // Raw image data: per-row filter byte 0 + RGBA pixels, top row first.
    std::vector<uint8_t> raw;
    raw.reserve(size_t(h) * (1 + size_t(w) * 4));
    for (int y = h - 1; y >= 0; y--) {
        raw.push_back(0);
        const uint8_t* row = rgbaBottomUp.data() + size_t(y) * w * 4;
        raw.insert(raw.end(), row, row + size_t(w) * 4);
    }

    uLong compLen = compressBound(raw.size());
    std::vector<uint8_t> comp(compLen);
    if (compress2(comp.data(), &compLen, raw.data(), raw.size(), 6) != Z_OK) return false;
    comp.resize(compLen);

    auto u32be = [](uint8_t* p, uint32_t v) {
        p[0] = uint8_t(v >> 24); p[1] = uint8_t(v >> 16);
        p[2] = uint8_t(v >> 8);  p[3] = uint8_t(v);
    };

    FILE* f = std::fopen(path, "wb");
    if (!f) return false;
    bool ok = true;

    auto chunk = [&](const char* type, const std::vector<uint8_t>& data) {
        uint8_t lenBuf[4];
        u32be(lenBuf, uint32_t(data.size()));
        std::fwrite(lenBuf, 1, 4, f);
        std::fwrite(type, 1, 4, f);
        uint32_t crc = crc32(0L, Z_NULL, 0);
        crc = crc32(crc, reinterpret_cast<const Bytef*>(type), 4);
        if (!data.empty()) {
            std::fwrite(data.data(), 1, data.size(), f);
            // Note: zlib's crc32 must not be called with a NULL buffer even
            // for len 0 (it would clobber the accumulator), hence the guard.
            crc = crc32(crc, data.data(), uLong(data.size()));
        }
        uint8_t crcBuf[4];
        u32be(crcBuf, crc);
        std::fwrite(crcBuf, 1, 4, f);
    };

    const uint8_t sig[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (std::fwrite(sig, 1, 8, f) != 8) ok = false;

    if (ok) {
        std::vector<uint8_t> ihdr(13);
        u32be(ihdr.data(), uint32_t(w));
        u32be(ihdr.data() + 4, uint32_t(h));
        ihdr[8] = 8;   // bit depth
        ihdr[9] = 6;   // color type RGBA
        ihdr[10] = 0; ihdr[11] = 0; ihdr[12] = 0;
        chunk("IHDR", ihdr);
        chunk("IDAT", comp);
        chunk("IEND", {});
    }
    std::fclose(f);
    return ok;
}

// ---------------------------------------------------------------------------
// Main
// ---------------------------------------------------------------------------
int main(int argc, char** argv) {
    // Arguments: [asset.xnb] [--screenshot out.png]
    std::string assetArg;
    std::string shotPath;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--screenshot" && i + 1 < argc) {
            shotPath = argv[++i];
        } else if (a == "--no-vsync") {
            gState.vsync = false;
        } else if (a.rfind("--", 0) != 0) {
            assetArg = a;
        }
    }

    // Environment overrides for diagnostics / clean captures.
    if (std::getenv("CMZ_NO_GRID")) gState.showGrid = false;
    if (std::getenv("CMZ_NO_AXES")) gState.showAxes = false;
    if (std::getenv("CMZ_WIREFRAME")) gState.wireframe = true;

    if (!glfwInit()) {
        std::fprintf(stderr, "glfwInit failed\n");
        return 1;
    }

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
    glfwWindowHint(GLFW_SAMPLES, 4);

    GLFWwindow* win = glfwCreateWindow(1280, 720, "CMZ Model Viewer", nullptr, nullptr);
    if (!win) {
        std::fprintf(stderr, "window creation failed\n");
        glfwTerminate();
        return 1;
    }
    glfwMakeContextCurrent(win);
    gWin = win;
    glfwSwapInterval(gState.vsync ? 1 : 0);

    // ImGui setup
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    ImGui::StyleColorsDark();
    {
        // Engine-like chrome: square windows, tight frames.
        ImGuiStyle& st = ImGui::GetStyle();
        st.WindowRounding = 0.0f;
        st.FrameRounding = 2.0f;
        st.WindowPadding = ImVec2(8, 8);
        st.ItemSpacing = ImVec2(8, 5);
    }
    ImGui_ImplGlfw_InitForOpenGL(win, true);
    ImGui_ImplOpenGL3_Init("#version 330");

    if (!initDebugOverlay()) return 1;
    if (!gState.renderer.init()) {
        std::fprintf(stderr, "renderer shader init failed\n");
        return 1;
    }
    if (!gState.shadows.init()) {
        // Not fatal: render without shadows.
        std::fprintf(stderr, "[shadow] init failed; shadows disabled\n");
        gState.shadows.setEnabled(false);
    }

    // Default browse directory: <game>/Content if we can find it.
    fs::path content = findContentDir();
    gState.browseDir = content.empty() ? fs::current_path().string() : content.string();

    // Skyboxes from the game's original assets (Content/Textures/Skys).
    if (!content.empty()) {
        gState.skybox.init();
        gState.skybox.loadFromDirectory((content / "Textures" / "Skys").string(),
                                        gState.texCache);
    }
    // Diagnostic: CMZ_SKYBOX=<name|index> selects a skybox deterministically;
    // CMZ_SKYBOX=off disables it.
    if (const char* skyArg = std::getenv("CMZ_SKYBOX")) {
        std::string s = skyArg;
        if (s == "off") {
            gState.skybox.setSelected(-1);
        } else if (!s.empty() && std::all_of(s.begin(), s.end(), ::isdigit)) {
            gState.skybox.setSelected(std::stoi(s));
        } else {
            for (size_t i = 0; i < gState.skybox.names().size(); i++)
                if (gState.skybox.names()[i] == s) gState.skybox.setSelected(int(i));
        }
    }
    // Diagnostic overrides for shading state (CMZ_PBR=off, CMZ_NORMAL_VIZ=1).
    if (const char* pbrArg = std::getenv("CMZ_PBR")) {
        std::string s = pbrArg;
        gState.render.pbr = !(s == "off" || s == "0" || s == "false");
    }
    if (const char* nv = std::getenv("CMZ_NORMAL_VIZ")) {
        std::string s = nv;
        gState.render.normalMapViz = !(s == "off" || s == "0" || s == "false");
    }
    // Shadow diagnostics: CMZ_SHADOWS=off disables; CMZ_SHADOW_RES=<n> sets
    // the depth-map resolution.
    if (const char* sh = std::getenv("CMZ_SHADOWS")) {
        std::string s = sh;
        if (s == "off" || s == "0" || s == "false") gState.shadows.setEnabled(false);
    }
    if (const char* shRes = std::getenv("CMZ_SHADOW_RES")) {
        int res = std::atoi(shRes);
        if (res > 0) gState.shadows.setResolution(res);
    }

    // Optional asset from the command line
    if (!assetArg.empty()) loadAssetFile(fs::path(assetArg));

    while (!glfwWindowShouldClose(win)) {
        glfwPollEvents();

        int fbw, fbh;
        glfwGetFramebufferSize(win, &fbw, &fbh);
        if (fbw <= 0 || fbh <= 0) continue;  // window not mapped yet
        glViewport(0, 0, fbw, fbh);

        // Start the ImGui frame first so its input queue is drained (io.MouseWheel)
        // and io.WantCaptureMouse is current before we drive the camera.
        ImGui_ImplOpenGL3_NewFrame();
        ImGui_ImplGlfw_NewFrame();
        ImGui::NewFrame();

        handleInput(win);

        gState.camera.aspect = fbh > 0 ? float(fbw) / float(fbh) : 1.0f;
        gState.camera.update();
        float view[16], proj[16], mvp[16];
        gState.camera.viewMatrix(view);
        gState.camera.projectionMatrix(proj);
        // mvp = proj * view (column-major)
        for (int i = 0; i < 4; i++)
            for (int r = 0; r < 4; r++) {
                float s = 0;
                for (int k = 0; k < 4; k++) s += proj[k * 4 + r] * view[i * 4 + k];
                mvp[i * 4 + r] = s;
            }

        glClearColor(0.09f, 0.09f, 0.11f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        glEnable(GL_DEPTH_TEST);

        // Skybox background (original game sky assets, when available).
        if (gState.skybox.valid()) {
            float viewRot[16];
            std::memcpy(viewRot, view, 16 * sizeof(float));
            viewRot[12] = viewRot[13] = viewRot[14] = 0.0f;  // rotation only
            gState.skybox.draw(viewRot, proj);
        }

        // Debug overlay
        if (gState.showGrid || gState.showAxes) {
            glUseProgram(gDebug.program);
            glUniformMatrix4fv(gDebug.locMVP, 1, GL_FALSE, mvp);
            glBindVertexArray(gDebug.vao);
            // Grid lines first, axes last (axes are the final 6 vertices).
            GLsizei gridCount = gState.showGrid ? GLsizei(gDebug.vertexCount - 6) : 0;
            if (gridCount > 0) glDrawArrays(GL_LINES, 0, gridCount);
            if (gState.showAxes) glDrawArrays(GL_LINES, gDebug.vertexCount - 6, 6);
            glBindVertexArray(0);
        }

        // Animation playback + CPU skinning (skinned models only).
        if (gState.animator.valid()) {
            static double lastAnimTime = 0.0;
            double now = glfwGetTime();
            float dt = lastAnimTime > 0.0 ? float(now - lastAnimTime) : 0.0f;
            lastAnimTime = now;
            if (dt > 0.1f) dt = 0.1f;  // clamp after stalls / first frame
            gState.animator.update(dt);
            gState.renderer.updateSkinned(gState.gpuModel, gState.animator.skinMats());
        }

        // Loaded model
        if (!gState.assetPath.empty() && !gState.gpuModel.parts.empty()) {
            // Shadow frustum is fitted from the current pose; the pose only
            // exists after the first skin update above.
            if (gState.shadowFitPending) {
                gState.shadows.fitToModel(gState.gpuModel, gState.render.lightDir);
                gState.shadowFitPending = false;
            }
            gState.render.camPos = {gState.camera.eye[0], gState.camera.eye[1],
                                    gState.camera.eye[2]};
            if (gState.shadows.enabled() && gState.render.pbr) {
                gState.shadows.renderDepth(gState.gpuModel);
                gState.render.shadowTex = gState.shadows.texture();
                std::memcpy(gState.render.shadowMatrix, gState.shadows.lightSpaceMatrix(),
                            16 * sizeof(float));
                gState.render.shadowTexel = gState.shadows.texelSize();
            } else {
                gState.render.shadowTex = 0;
            }
            gState.renderer.draw(gState.gpuModel, mvp, gState.wireframe, gState.meshVisible,
                                 gState.render);
        }

        // Screenshot mode: capture this frame (3D only, no UI) and exit.
        // CMZ_UI_SHOT=1 additionally renders the ImGui layout into the shot.
        if (!shotPath.empty()) {
            static int shotFrame = 0;
            shotFrame++;
            const bool wantUI = std::getenv("CMZ_UI_SHOT") != nullptr;
            if (wantUI) {
                drawUI(mvp);
                // The dock layout builds once the window size stabilizes,
                // and ImGui hides freshly created windows for one frame.
                // Capture the first frame where panels exist and are shown.
                ImGuiWindow* insp = ImGui::FindWindowByName("Inspector");
                if (!insp || insp->Hidden) continue;
            }
            if (std::getenv("CMZ_UI_DEBUG")) dumpUILayout();
            if (wantUI) {
                ImGui::Render();
                ImDrawData* dd = ImGui::GetDrawData();
                if (std::getenv("CMZ_UI_DEBUG") && dd)
                    std::fprintf(stderr, "[ui-dbg] drawdata lists=%d verts=%d\n",
                                 dd->CmdLists.Size, dd->TotalVtxCount);
                ImGui_ImplOpenGL3_RenderDrawData(dd);
            }
            glFinish();
            std::vector<uint8_t> pixels(size_t(fbw) * size_t(fbh) * 4);
            glReadPixels(0, 0, fbw, fbh, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
            if (writePng(shotPath.c_str(), fbw, fbh, pixels))
                std::fprintf(stderr, "[viewer] wrote screenshot %s\n", shotPath.c_str());
            else
                std::fprintf(stderr, "[viewer] screenshot write FAILED\n");
            break;
        }

        // F = frame the loaded asset (checked inside the frame so ImGui input
        // state is current). F5 = reset the dock layout to its defaults.
        if (ImGui::IsKeyPressed(ImGuiKey_F) && !gState.assetPath.empty()) frameOnAsset();
        if (ImGui::IsKeyPressed(ImGuiKey_F5)) gResetLayoutRequested = true;

        if (!std::getenv("CMZ_NO_UI")) drawUI(mvp);
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());

        // Live layout diagnostics: dump the dock geometry periodically
        // (every frame while exercising the reset path).
        if (std::getenv("CMZ_UI_LIVE_DEBUG")) {
            static int uiDbgFrames = 0;
            const int period = std::getenv("CMZ_UI_TEST_RESET") ? 1 : 30;
            if (++uiDbgFrames % period == 0) dumpUILayout();
        }

        glfwSwapBuffers(win);

        // Frame statistics, recomputed once per second. Set CMZ_FPS_LOG=1 to
        // also log to stderr (useful for headless/diagnostic runs).
        {
            static int frames = 0;
            static double lastReport = 0.0;
            double now = glfwGetTime();
            frames++;
            if (now - lastReport >= 1.0) {
                double secs = now - lastReport;
                gState.fps = float(frames / secs);
                gState.frameMs = float(1000.0 * secs / frames);
                lastReport = now;
                frames = 0;
                if (std::getenv("CMZ_FPS_LOG"))
                    std::fprintf(stderr, "[viewer] fps=%.1f frame=%.2f ms\n",
                                 gState.fps, gState.frameMs);
            }
        }
    }

    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    gState.skybox.shutdown();
    gState.shadows.shutdown();
    gState.renderer.shutdown();
    glfwDestroyWindow(win);
    glfwTerminate();
    return 0;
}