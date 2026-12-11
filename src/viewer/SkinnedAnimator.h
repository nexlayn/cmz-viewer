// CPU skinning + animation playback for classic skinned characters.
//
// Conventions verified against the game's own decompiled code
// (DNA.Drawing.Bone / Skeleton / AnimationClip / SkinnedModelEntity) and the
// stored content data:
//   * Clip keys are per-bone LOCAL parent-relative TRS, sampled like
//     AnimationClip.CopyTransforms (truncated frame index, slerp/lerp to the
//     next key, clamped to the last key past the end).
//   * Local matrix composition follows Bone.ComposeTransform:
//     M = CreateScale(s) * CreateFromQuaternion(r), translation := t
//     (XNA row-major storage, column-vector semantics: v' = S*R*v + t).
//   * Absolute bone transforms follow Skeleton.CopyAbsoluteBoneTransformsTo:
//     world[child] = local[child] * world[parent]  (parent applied first).
//   * Skin matrices follow SkinnedModelEntity.UpdateSkinTransforms:
//     skin[i] = InverseBindPose[i] * world[i], using the stored inverse-bind
//     array (verified equal to inv(bindAbs) within float precision).
#pragma once

#include "parsing/XnbTypes.h"

#include <memory>
#include <string>
#include <vector>

namespace cmz {

// Animation playback state for one loaded skinned model. Holds references to
// the parsed asset's skin data (the asset must outlive this object).
class SkinnedAnimator {
public:
    // Sets up from the loaded model's skin tag. Returns false when the model
    // carries no SkinedAnimationData.
    bool setup(const Model& model);

    void clear();

    // Advances playback by dt seconds and refreshes skinMats().
    void update(float dt);

    // --- UI-facing state ---
    const std::vector<std::pair<std::string, std::shared_ptr<AnimationClip>>>& clips() const {
        return clips_;
    }
    int clipIndex() const { return clipIndex_; }
    void setClipIndex(int i);
    bool playing() const { return playing_; }
    void setPlaying(bool p) { playing_ = p; }
    bool loop() const { return loop_; }
    void setLoop(bool l) { loop_ = l; }
    float speed() const { return speed_; }
    void setSpeed(float s) { speed_ = s < 0.05f ? 0.05f : s; }
    double time() const { return time_; }
    void setTime(double t);
    double duration() const;

    // Per-bone skin matrices (invBind * absolute), skeleton order.
    const std::vector<Mat4>& skinMats() const { return skinMats_; }

    bool valid() const { return !skinMats_.empty(); }
    size_t boneCount() const { return skinMats_.size(); }

private:
    void computeFrame(float frameFloat, const AnimationClip& clip);  // sample clip
    void composeSkin();                   // local -> absolute -> skin matrices

    const Skeleton* skeleton_ = nullptr;
    std::vector<std::pair<std::string, std::shared_ptr<AnimationClip>>> clips_;
    std::vector<Mat4> invBind_;          // stored inverse bind poses (skeleton order)
    std::vector<Mat4> bindLocal_;        // skeleton bind-local transforms
    std::vector<Mat4> curLocal_;
    std::vector<Mat4> curAbs_;
    std::vector<Mat4> skinMats_;

    int clipIndex_ = 0;
    double time_ = 0.0;
    bool playing_ = true;
    bool loop_ = true;
    float speed_ = 1.0f;
};

}  // namespace cmz
