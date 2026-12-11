// Builds GPU-side meshes from parsed XNB models and draws them.
//
// Vertex/index data comes from the asset's shared-resource tables (uploaded
// once per shared buffer); each mesh part gets its own VAO referencing the
// shared buffers plus its index sub-range. Textures are resolved from each
// part's DNAEffect "DiffuseTexture" parameter and uploaded via TextureCache.
//
// Shading supports two paths selected per-frame by RenderSettings::pbr:
//   - PBR: metallic-roughness Cook-Torrance (GGX + Smith + Schlick) with
//     optional normal map, using only the material channels the original
//     assets actually provide (see MaterialParams below).
//   - Legacy: the original simple half-Lambert path, kept as a fallback so
//     the viewer's previous appearance remains reproducible.
#pragma once

#include <GL/glcorearb.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "parsing/XnbTypes.h"
#include "viewer/TextureCache.h"

namespace cmz {

// Per-material PBR parameters extracted from the original asset data.
// Only channels that exist in the XNB are populated; everything else keeps
// its neutral default (we never fabricate a channel the format lacks).
struct MaterialParams {
    float metallic = 0.0f;        // DNAEffect "Metallic" (absent -> dielectric)
    float roughness = 0.6f;       // no roughness channel exists in the format
    Vec3 emissive{0, 0, 0};       // DNAEffect "EmissiveColor" * w (w=0 -> none)
    float specularStrength = 1.0f;  // DNAEffect "specStr" (scales the spec lobe)
    float bumpScale = 1.0f;       // DNAEffect "Bump" (normal-map strength)
};

// One drawable mesh part.
struct GpuMeshPart {
    GLuint vao = 0;
    GLenum indexType = GL_UNSIGNED_SHORT;
    size_t indexByteOffset = 0;   // byte offset into the shared EBO
    GLsizei indexCount = 0;
    GLuint texture = 0;           // diffuse texture (0 = untextured)
    GLuint normalMap = 0;         // normal map texture (0 = none)
    // Provenance of the bound textures, for the material inspection UI.
    std::string texName;          // resolved asset key of the diffuse texture
    std::string normalName;       // resolved asset key of the normal map
    int32_t texW = 0, texH = 0;   // diffuse dimensions (0 = none)
    int32_t texFormat = -1;       // SurfaceFormat value (-1 = none)
    Vec4 diffuseColor{1, 1, 1, 1};
    bool useVertexColor = false;
    bool hasNormal = false;
    int32_t meshIndex = -1;       // owning mesh (for visibility toggles)

    MaterialParams mat;           // PBR material parameters

    // --- skinned parts (CPU skinning; see SkinnedAnimator) ---
    bool skinned = false;
    GLuint skinVao = 0;           // dynamic VAO (skinned parts only)
    GLuint skinVbo = 0;           // dynamic VBO holding skinned positions
    int32_t skinOutStride = 0;    // bytes: pos3 + norm3 [+ uv2] [+ color4]
    // Source vertex data (points into the parsed asset's shared resources;
    // valid as long as the load tree is alive).
    const VertexBuffer* srcVB = nullptr;
    int32_t vertOffset = 0;       // part's first vertex within srcVB
    int32_t srcStride = 0;
    int32_t srcPosOff = -1, srcNormOff = -1, srcUVOff = -1, srcColorOff = -1;
    int32_t srcBlendIdxOff = -1, srcBlendWOff = -1;
    int32_t vertCount = 0;
    std::vector<float> skinStaging;  // CPU-side skinned output (pos/norm/uv[/color])
};

struct GpuModel {
    std::vector<GpuMeshPart> parts;
    std::vector<GLuint> ownedBuffers;  // VBOs/EBOs deleted by clear()
};

// Per-frame lighting + shading state, owned by the viewer UI.
struct RenderSettings {
    bool pbr = true;               // false -> legacy half-Lambert path
    Vec3 lightDir{0.4f, 0.85f, 0.45f};  // direction TOWARD the light (world)
    Vec3 lightColor{1, 1, 1};
    // Default compensates the BRDF's 1/PI energy normalization so that the
    // PBR path's default exposure roughly matches the legacy look.
    float lightIntensity = 3.0f;
    Vec3 ambientColor{0.45f, 0.5f, 0.6f};
    float ambientIntensity = 0.4f;
    Vec3 camPos{0, 0, 0};          // world-space camera position (for specular)
    bool normalMapViz = false;     // debug: output the decoded normal as color

    // Shadow mapping state (filled by the viewer from the ShadowMap object;
    // shadowTex == 0 disables shadows for this frame). Shadows only affect
    // the PBR path; the legacy path stays pixel-identical to the original.
    GLuint shadowTex = 0;
    float shadowMatrix[16] = {};   // light-space ortho * view
    float shadowTexel = 1.0f / 1024.0f;
};

class ModelRenderer {
public:
    // Compiles the draw shader. Returns false on failure (logs to stderr).
    bool init();
    void shutdown();

    // Builds GPU meshes for `asset`. `textureIndex` maps canonicalized asset
    // paths to their Texture2D data (built by the viewer from the load tree).
    // Buffers/textures are appended to `out`; call clear() before reuse.
    void build(GpuModel& out, const ParsedAsset& asset,
               const std::unordered_map<std::string, const Texture2D*>& textureIndex,
               TextureCache& texCache);

    void clear(GpuModel& model);

    // CPU-skinned parts of `model` using `skinMats` (one matrix per skeleton
    // bone, SkinnedAnimator::skinMats()). Must be called before draw() each
    // frame; no-op when the model has no skinned parts.
    void updateSkinned(GpuModel& model, const std::vector<Mat4>& skinMats);

    // Draws all parts with the given lighting/shading settings.
    // `meshVisibility` may be empty (draw everything); otherwise parts whose
    // mesh is marked false are skipped.
    void draw(const GpuModel& model, const float mvp[16], bool wireframe,
              const std::vector<bool>& meshVisibility, const RenderSettings& settings);

private:
    GLuint program_ = 0;
    GLint locMVP_ = -1;
    GLint locUseTex_ = -1;
    GLint locUseVColor_ = -1;
    GLint locTex_ = -1;
    GLint locNormalMap_ = -1;
    GLint locUseNormalMap_ = -1;
    GLint locDiffuse_ = -1;
    GLint locCamPos_ = -1;
    GLint locLightDir_ = -1;
    GLint locLightColor_ = -1;
    GLint locLightIntensity_ = -1;
    GLint locAmbientColor_ = -1;
    GLint locAmbientIntensity_ = -1;
    GLint locPBR_ = -1;
    GLint locMetallic_ = -1;
    GLint locRoughness_ = -1;
    GLint locEmissive_ = -1;
    GLint locSpecularStrength_ = -1;
    GLint locBumpScale_ = -1;
    GLint locNormalViz_ = -1;
    GLint locShadowMap_ = -1;
    GLint locShadowEnabled_ = -1;
    GLint locShadowTexel_ = -1;
    GLint locShadowMat_ = -1;
};

}  // namespace cmz