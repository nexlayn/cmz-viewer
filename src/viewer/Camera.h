// Orbit/pan/zoom camera for the viewer. No GL dependencies; matrices are
// produced in column-major layout ready for OpenGL.
#pragma once

#include <cmath>

namespace cmz {

struct Camera {
    // Orbit state
    float target[3] = {0.0f, 0.0f, 0.0f};
    float distance = 6.0f;
    float yawDeg = -55.0f;   // rotation around Y
    float pitchDeg = 25.0f;  // rotation around the camera's right axis

    // Projection
    float fovDegrees = 50.0f;
    float nearZ = 0.02f;
    float farZ = 500.0f;
    float aspect = 16.0f / 9.0f;

    // Derived once per frame by update():
    float eye[3] = {0.0f, 0.0f, 6.0f};
    float front[3] = {0.0f, 0.0f, -1.0f};
    float right[3] = {1.0f, 0.0f, 0.0f};
    float up[3] = {0.0f, 1.0f, 0.0f};

    // Recomputes eye/front/right/up from the orbit state.
    void update();

    // Mouse-driven movement. dx/dy are pixels; sens is a tuning factor.
    void orbit(float dx, float dy, float sens = 0.01f);
    // Screen-space pan (moves the orbit target in the camera plane).
    void pan(float dx, float dy, float viewportHeight);
    // Wheel zoom (positive delta = zoom in).
    void zoom(float delta);

    // Frames a sphere: moves the target to its center and sets the distance
    // so the sphere fills the viewport.
    void frameSphere(const float center[3], float radius);

    // Column-major view matrix.
    void viewMatrix(float out[16]) const;
    // Column-major perspective matrix.
    void projectionMatrix(float out[16]) const;
};

}  // namespace cmz