// Directional-light shadow mapping: renders the scene depth from the light's
// point of view into a depth texture; the main shader PCF-filters it.
//
// The light-space ortho frustum is fitted to the loaded model's world-space
// AABB, so a single directional light gives tight shadows with no manual
// tuning. Skinned parts work because CPU skinning writes world-space
// positions into the dynamic VBOs before both the main and shadow passes.
#pragma once

#include <GL/glcorearb.h>
#include <vector>

#include "parsing/XnbTypes.h"
#include "viewer/ModelRenderer.h"

namespace cmz {

class ShadowMap {
public:
    // Compiles the depth-only shader and creates the FBO/depth texture.
    bool init();
    void shutdown();

    bool enabled() const { return enabled_; }
    void setEnabled(bool e) { enabled_ = e; }
    int resolution() const { return resolution_; }

    // Recreates the depth attachment at the given resolution (clamped to
    // [256, 4096]). No-op when the resolution is unchanged.
    void setResolution(int res);

    // Fits the light-space ortho frustum to the model's world AABB along
    // `lightDir` (direction TOWARD the light). Call after loading a model or
    // changing the light direction.
    void fitToModel(const GpuModel& model, const Vec3& lightDir);

    // Depth pass: draws every part's geometry from the light into the depth
    // texture. Call once per frame before the main (shaded) draw.
    void renderDepth(const GpuModel& model);

    // Depth texture (bind to a sampler unit) and the light-space matrix
    // (ortho * view, column-major) the shader needs to transform world
    // positions into shadow space.
    GLuint texture() const { return depthTex_; }
    const float* lightSpaceMatrix() const { return lightSpace_; }
    float texelSize() const { return 1.0f / float(resolution_); }

private:
    void ensureFBO();

    bool enabled_ = true;
    int resolution_ = 1024;

    GLuint program_ = 0;
    GLint locLightSpaceMVP_ = -1;

    GLuint fbo_ = 0;
    GLuint depthTex_ = 0;

    // ortho * view, column-major, plus cached fit data.
    float lightSpace_[16] = {};
    Vec3 lightCenter_{0, 0, 0};
    float lightRadius_ = 1.0f;
};

}  // namespace cmz