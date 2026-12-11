// SkinnedAnimator implementation (see SkinnedAnimator.h).
#include "viewer/SkinnedAnimator.h"

#include <algorithm>
#include <cmath>

namespace cmz {
namespace {

Mat4 matMul(const Mat4& a, const Mat4& b) {
    Mat4 r;
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 4; j++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}

Mat4 matScale(float x, float y, float z) {
    Mat4 m;
    m.m[0] = x; m.m[5] = y; m.m[10] = z;
    return m;
}

Mat4 matFromQuat(const Quat& q) {
    float n = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    Mat4 m;  // identity
    if (n == 0.0f) return m;
    float ax = q.x / n, ay = q.y / n, az = q.z / n, aw = q.w / n;
    float x2 = ax * ax, y2 = ay * ay, z2 = az * az;
    // XNA row-major / row-vector convention (v' = v * M): CreateFromQuaternion
    // is the transpose of the usual column-vector quaternion matrix. Verified
    // against the 1.9.8 content: S * R^T + t reproduces the skeleton bind
    // matrices exactly for bones held at bind pose in clip frame 0.
    m.m[0]  = 1 - 2 * (y2 + z2);
    m.m[1]  = 2 * (ax * ay + aw * az);
    m.m[2]  = 2 * (ax * az - aw * ay);
    m.m[4]  = 2 * (ax * ay - aw * az);
    m.m[5]  = 1 - 2 * (x2 + z2);
    m.m[6]  = 2 * (ay * az + aw * ax);
    m.m[8]  = 2 * (ax * az + aw * ay);
    m.m[9]  = 2 * (ay * az - aw * ax);
    m.m[10] = 1 - 2 * (x2 + y2);
    return m;
}

// Bone.ComposeTransform: M = CreateScale(s) * CreateFromQuaternion(r), then
// Translation := t (XNA keeps translation in the last row, row-major storage).
Mat4 trsLocal(const Vec3& s, const Quat& r, const Vec3& t) {
    Mat4 m = matMul(matScale(s.x, s.y, s.z), matFromQuat(r));
    m.m[12] = t.x; m.m[13] = t.y; m.m[14] = t.z;
    return m;
}

Vec3 vecLerp(const Vec3& a, const Vec3& b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

Quat quatSlerp(const Quat& a, const Quat& b, float t) {
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    Quat src = a;
    if (dot < 0.0f) {
        dot = -dot;
        src = {-a.x, -a.y, -a.z, -a.w};
    }
    if (dot > 0.9999f) {
        // Very close: linear interpolate + normalize (avoids division blowup).
        Quat r{src.x + (b.x - src.x) * t, src.y + (b.y - src.y) * t,
               src.z + (b.z - src.z) * t, src.w + (b.w - src.w) * t};
        float n = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
        if (n > 0) return {r.x / n, r.y / n, r.z / n, r.w / n};
        return r;
    }
    float theta = std::acos(dot);
    float sinTheta = std::sin(theta);
    float wa = std::sin((1.0f - t) * theta) / sinTheta;
    float wb = std::sin(t * theta) / sinTheta;
    return {src.x * wa + b.x * wb, src.y * wa + b.y * wb,
            src.z * wa + b.z * wb, src.w * wa + b.w * wb};
}

}  // namespace

bool SkinnedAnimator::setup(const Model& model) {
    clear();
    std::shared_ptr<SkinnedAnimationData> skin = model.skin;
    if (!skin) {
        for (const Mesh& m : model.meshes)
            if (m.skin) { skin = m.skin; break; }
    }
    if (!skin || !skin->skeleton || skin->skeleton->bones.empty()) return false;

    skeleton_ = skin->skeleton.get();
    clips_ = skin->clips;
    const size_t n = skeleton_->bones.size();

    bindLocal_.resize(n);
    for (size_t i = 0; i < n; i++) bindLocal_[i] = skeleton_->bones[i].transform;

    // Stored inverse bind poses (the game uses these directly). Verified for
    // the 1.9.8 content: equal to inv(bindAbs) within float precision, where
    // bindAbs[child] = bindLocal[child] * bindAbs[parent].
    invBind_.resize(n, Mat4{});
    for (size_t i = 0; i < n && i < skin->inverseBindPose.size(); i++)
        invBind_[i] = skin->inverseBindPose[i];

    curLocal_.resize(n);
    curAbs_.resize(n);
    skinMats_.resize(n);
    if (clips_.empty()) clipIndex_ = -1;
    update(0.0f);
    return true;
}

void SkinnedAnimator::clear() {
    skeleton_ = nullptr;
    clips_.clear();
    invBind_.clear();
    bindLocal_.clear();
    curLocal_.clear();
    curAbs_.clear();
    skinMats_.clear();
    clipIndex_ = 0;
    time_ = 0.0;
    playing_ = true;
    loop_ = true;
    speed_ = 1.0f;
}

double SkinnedAnimator::duration() const {
    if (clipIndex_ < 0 || clipIndex_ >= (int)clips_.size()) return 0.0;
    const auto& clip = clips_[clipIndex_].second;
    return clip ? double(clip->durationTicks) / 1.0e7 : 0.0;
}

void SkinnedAnimator::setClipIndex(int i) {
    if (i < 0 || i >= (int)clips_.size()) return;
    clipIndex_ = i;
    time_ = 0.0;
    update(0.0f);
}

void SkinnedAnimator::setTime(double t) {
    double dur = duration();
    time_ = std::clamp(t, 0.0, dur);
    update(0.0f);
}

void SkinnedAnimator::update(float dt) {
    if (skinMats_.empty()) return;
    if (playing_ && clipIndex_ >= 0) {
        double dur = duration();
        time_ += double(dt) * double(speed_);
        if (dur <= 0.0) {
            time_ = 0.0;
        } else if (loop_) {
            if (time_ >= dur) time_ = std::fmod(time_, dur);
        } else if (time_ >= dur) {
            time_ = dur;
            playing_ = false;  // hold the final frame
        }
    }
    if (clipIndex_ >= 0) {
        const auto& clip = clips_[clipIndex_].second;
        if (clip) {
            float frameFloat = float(clip->frameRate) * float(time_);
            computeFrame(frameFloat, *clip);
        }
    }
    composeSkin();
}

// Samples the clip at a fractional frame index, following
// AnimationClip.CopyTransforms semantics exactly (including its quirk that
// the last two keys are never interpolated).
void SkinnedAnimator::computeFrame(float frameFloat, const AnimationClip& clip) {
    int num2 = int(frameFloat);
    if (num2 < 0) num2 = 0;
    float num3 = frameFloat - float(num2);
    const size_t n = skeleton_->bones.size();

    for (size_t i = 0; i < n; i++) {
        const std::vector<Vec3>* poss = (i < clip.positions.size()) ? &clip.positions[i] : nullptr;
        const std::vector<Quat>* rots = (i < clip.rotations.size()) ? &clip.rotations[i] : nullptr;
        const std::vector<Vec3>* scals = (i < clip.scales.size()) ? &clip.scales[i] : nullptr;
        if (!poss && !rots && !scals) {
            curLocal_[i] = bindLocal_[i];  // bone not animated: hold bind pose
            continue;
        }
        Vec3 t{0, 0, 0};
        Quat r{0, 0, 0, 1};
        Vec3 s{1, 1, 1};
        if (poss) {
            int len = int(poss->size());
            if (num2 >= len) t = poss->back();
            else {
                t = (*poss)[num2];
                if (num2 < len - 2) t = vecLerp((*poss)[num2], (*poss)[num2 + 1], num3);
            }
        }
        if (rots) {
            int len = int(rots->size());
            if (num2 >= len) r = rots->back();
            else {
                r = (*rots)[num2];
                if (num2 < len - 2) r = quatSlerp((*rots)[num2], (*rots)[num2 + 1], num3);
            }
        }
        if (scals) {
            int len = int(scals->size());
            if (num2 >= len) s = scals->back();
            else {
                s = (*scals)[num2];
                if (num2 < len - 2) s = vecLerp((*scals)[num2], (*scals)[num2 + 1], num3);
            }
        }
        curLocal_[i] = trsLocal(s, r, t);
    }
}

void SkinnedAnimator::composeSkin() {
    const size_t n = skinMats_.size();
    for (size_t i = 0; i < n; i++) {
        int p = skeleton_->bones[i].parentIndex;
        curAbs_[i] = (p >= 0 && size_t(p) < n) ? matMul(curLocal_[i], curAbs_[p])
                                               : curLocal_[i];
        skinMats_[i] = matMul(invBind_[i], curAbs_[i]);
    }
}

}  // namespace cmz
