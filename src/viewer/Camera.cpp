// Orbit camera implementation (see Camera.h).
#include "viewer/Camera.h"

#include <cmath>
#include <cstring>

namespace cmz {

namespace {
constexpr float kPi = 3.14159265358979323846f;
float deg2rad(float d) { return d * (kPi / 180.0f); }
}  // namespace

void Camera::update() {
    // Clamp pitch so we never flip over the poles.
    if (pitchDeg > 89.0f) pitchDeg = 89.0f;
    if (pitchDeg < -89.0f) pitchDeg = -89.0f;

    float yaw = deg2rad(yawDeg);
    float pitch = deg2rad(pitchDeg);
    float cp = std::cos(pitch), sp = std::sin(pitch);
    float cy = std::cos(yaw), sy = std::sin(yaw);

    // Eye offset from the target (spherical coordinates).
    float ox = distance * cp * sy;
    float oy = distance * sp;
    float oz = distance * cp * cy;

    eye[0] = target[0] + ox;
    eye[1] = target[1] + oy;
    eye[2] = target[2] + oz;

    // View direction: from eye toward the target, normalized.
    float fx = -ox / distance, fy = -oy / distance, fz = -oz / distance;
    front[0] = fx; front[1] = fy; front[2] = fz;

    // right = normalize(cross(front, worldUp)); worldUp = (0,1,0)
    // cross(f, up) = (fy*0 - fz*1, fz*0 - fx*0, fx*1 - fy*0) = (-fz, 0, fx)
    float rx = -fz, rz = fx;
    float rl = std::sqrt(rx * rx + rz * rz);
    if (rl < 1e-6f) {  // looking straight down/up: pick an arbitrary right
        right[0] = 1.0f; right[1] = 0.0f; right[2] = 0.0f;
    } else {
        right[0] = rx / rl; right[1] = 0.0f; right[2] = rz / rl;
    }

    // up = cross(right, front)
    up[0] = right[1] * fz - right[2] * fy;
    up[1] = right[2] * fx - right[0] * fz;
    up[2] = right[0] * fy - right[1] * fx;
}

void Camera::orbit(float dx, float dy, float sens) {
    yawDeg += dx * sens;
    pitchDeg += dy * sens;
}

void Camera::pan(float dx, float dy, float viewportHeight) {
    // World units per pixel at the target plane.
    float scale = distance * std::tan(deg2rad(fovDegrees) * 0.5f) * 2.0f;
    if (viewportHeight > 0.0f) scale /= viewportHeight;
    target[0] -= (right[0] * dx - up[0] * dy) * scale;
    target[1] -= (right[1] * dx - up[1] * dy) * scale;
    target[2] -= (right[2] * dx - up[2] * dy) * scale;
}

void Camera::zoom(float delta) {
    distance *= std::pow(0.9f, delta);
    if (distance < nearZ * 2.0f) distance = nearZ * 2.0f;
    if (distance > farZ * 0.9f) distance = farZ * 0.9f;
}

void Camera::frameSphere(const float center[3], float radius) {
    target[0] = center[0]; target[1] = center[1]; target[2] = center[2];
    if (radius <= 0.0f) radius = 1.0f;
    distance = radius / std::tan(deg2rad(fovDegrees) * 0.5f) * 1.35f;
    if (distance < nearZ * 4.0f) distance = nearZ * 4.0f;
    if (distance > farZ * 0.9f) distance = farZ * 0.9f;
}

void Camera::viewMatrix(float out[16]) const {
    // Column-major OpenGL view matrix.
    out[0] = right[0]; out[1] = up[0]; out[2] = -front[0]; out[3] = 0.0f;
    out[4] = right[1]; out[5] = up[1]; out[6] = -front[1]; out[7] = 0.0f;
    out[8] = right[2]; out[9] = up[2]; out[10] = -front[2]; out[11] = 0.0f;
    out[12] = -(right[0] * eye[0] + right[1] * eye[1] + right[2] * eye[2]);
    out[13] = -(up[0] * eye[0] + up[1] * eye[1] + up[2] * eye[2]);
    out[14] = front[0] * eye[0] + front[1] * eye[1] + front[2] * eye[2];
    out[15] = 1.0f;
}

void Camera::projectionMatrix(float out[16]) const {
    std::memset(out, 0, 16 * sizeof(float));
    float f = 1.0f / std::tan(deg2rad(fovDegrees) * 0.5f);
    out[0] = f / aspect;
    out[5] = f;
    out[10] = (farZ + nearZ) / (nearZ - farZ);
    out[11] = -1.0f;
    out[14] = (2.0f * farZ * nearZ) / (nearZ - farZ);
}

}  // namespace cmz