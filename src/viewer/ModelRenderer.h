// Builds GPU-side meshes from parsed XNB models and draws them.
//
// Vertex/index data comes from the asset's shared-resource tables (uploaded
// once per shared buffer); each mesh part gets its own VAO referencing the
// shared buffers plus its index sub-range. Textures are resolved from each
// part's DNAEffect "DiffuseTexture" parameter and uploaded via TextureCache.
#pragma once

#include <GL/glcorearb.h>
#include <string>
#include <unordered_map>
#include <vector>

#include "parsing/XnbTypes.h"
#include "viewer/TextureCache.h"

namespace cmz {

// One drawable mesh part.
struct GpuMeshPart {
    GLuint vao = 0;
    GLenum indexType = GL_UNSIGNED_SHORT;
    size_t indexByteOffset = 0;   // byte offset into the shared EBO
    GLsizei indexCount = 0;
    GLuint texture = 0;           // diffuse texture (0 = untextured)
    Vec4 diffuseColor{1, 1, 1, 1};
    bool useVertexColor = false;
    bool hasNormal = false;
    int32_t meshIndex = -1;       // owning mesh (for visibility toggles)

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

    // Draws all parts. `meshVisibility` may be empty (draw everything);
    // otherwise parts whose mesh is marked false are skipped.
    void draw(const GpuModel& model, const float mvp[16], bool wireframe,
              const std::vector<bool>& meshVisibility);

private:
    GLuint program_ = 0;
    GLint locMVP_ = -1;
    GLint locUseTex_ = -1;
    GLint locUseVColor_ = -1;
    GLint locTex_ = -1;
    GLint locDiffuse_ = -1;
    GLint locLightDir_ = -1;
};

}  // namespace cmz