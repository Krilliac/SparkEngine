/**
 * @file SkeletalAnimation.cpp
 * @brief Low-level skeletal animation evaluation — keyframe interpolation, clip sampling,
 *        transform blending, and skinning matrix computation
 *
 * Extracted from AnimationSystem.cpp to keep each file focused on a single responsibility.
 */
#include "../../Core/Platform.h"
#include "AnimationSystem.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>
#include <cstdint>

using namespace DirectX;
namespace Spark::Animation
{

    namespace
    {
        constexpr float kCoincidentKeyEpsilon = 1.0e-8f;
        constexpr float kMinQuatNormSq = 1.0e-12f;
        constexpr float kMinTotalBlendWeight = 1.0e-6f;

        XMFLOAT3 SanitizePositionVec3(const XMFLOAT3& v) noexcept
        {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            {
                return {0.0f, 0.0f, 0.0f};
            }
            return v;
        }

        XMFLOAT3 SanitizeScaleVec3(const XMFLOAT3& v) noexcept
        {
            if (!std::isfinite(v.x) || !std::isfinite(v.y) || !std::isfinite(v.z))
            {
                return {1.0f, 1.0f, 1.0f};
            }
            return v;
        }

        XMFLOAT4 SanitizeQuaternion(const XMFLOAT4& q) noexcept
        {
            if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w))
            {
                return {0.0f, 0.0f, 0.0f, 1.0f};
            }
            const double lenSq = static_cast<double>(q.x) * q.x + static_cast<double>(q.y) * q.y +
                                 static_cast<double>(q.z) * q.z + static_cast<double>(q.w) * q.w;
            if (!std::isfinite(lenSq) || lenSq <= static_cast<double>(kMinQuatNormSq))
            {
                return {0.0f, 0.0f, 0.0f, 1.0f};
            }
            const float invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
            return {q.x * invLen, q.y * invLen, q.z * invLen, q.w * invLen};
        }

        XMVECTOR SanitizeQuaternionVec(XMVECTOR q) noexcept
        {
            XMFLOAT4 raw{};
            XMStoreFloat4(&raw, q);
            const XMFLOAT4 clean = SanitizeQuaternion(raw);
            return XMLoadFloat4(&clean);
        }

        bool IsFiniteFloat4x4(const XMFLOAT4X4& mat) noexcept
        {
            for (int r = 0; r < 4; ++r)
            {
                for (int c = 0; c < 4; ++c)
                {
                    if (!std::isfinite(mat.m[r][c]))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        XMFLOAT4X4 MakeIdentityFloat4x4() noexcept
        {
            XMFLOAT4X4 identity{};
            XMStoreFloat4x4(&identity, XMMatrixIdentity());
            return identity;
        }

        XMFLOAT4X4 SanitizeMatrixOrIdentity(const XMFLOAT4X4& mat) noexcept
        {
            return IsFiniteFloat4x4(mat) ? mat : MakeIdentityFloat4x4();
        }

        bool TryDecomposeTRS(const XMFLOAT4X4& mat, XMFLOAT3& outScale, XMFLOAT4& outRot, XMFLOAT3& outTrans) noexcept
        {
            if (!IsFiniteFloat4x4(mat))
            {
                outScale = {1.0f, 1.0f, 1.0f};
                outRot = {0.0f, 0.0f, 0.0f, 1.0f};
                outTrans = {0.0f, 0.0f, 0.0f};
                return false;
            }

            XMVECTOR s{};
            XMVECTOR r{};
            XMVECTOR t{};
            if (!XMMatrixDecompose(&s, &r, &t, XMLoadFloat4x4(&mat)))
            {
                outScale = {1.0f, 1.0f, 1.0f};
                outRot = {0.0f, 0.0f, 0.0f, 1.0f};
                outTrans = {mat.m[3][0], mat.m[3][1], mat.m[3][2]};
                outTrans = SanitizePositionVec3(outTrans);
                return false;
            }

            XMFLOAT3 rawScale{};
            XMFLOAT4 rawRot{};
            XMFLOAT3 rawTrans{};
            XMStoreFloat3(&rawScale, s);
            XMStoreFloat4(&rawRot, r);
            XMStoreFloat3(&rawTrans, t);

            outScale = SanitizeScaleVec3(rawScale);
            outRot = SanitizeQuaternion(rawRot);
            outTrans = SanitizePositionVec3(rawTrans);
            return true;
        }

        template <typename KeyT> bool AreKeyTimesSortedAndFinite(const std::vector<KeyT>& keys) noexcept
        {
            if (keys.empty())
            {
                return true;
            }
            if (!std::isfinite(keys[0].time))
            {
                return false;
            }
            for (size_t i = 1; i < keys.size(); ++i)
            {
                if (!std::isfinite(keys[i].time) || keys[i].time < keys[i - 1].time)
                {
                    return false;
                }
            }
            return true;
        }

        template <typename KeyT>
        bool TryBracketKeyframes(const std::vector<KeyT>& keys, float sampleTime, size_t& outIdx0, size_t& outIdx1,
                                 float& outAlpha) noexcept
        {
            outIdx0 = 0;
            outIdx1 = 0;
            outAlpha = 0.0f;

            if (keys.empty())
            {
                return false;
            }

            const float safeTime = std::isfinite(sampleTime) ? sampleTime : 0.0f;
            if (keys.size() == 1)
            {
                return true;
            }

            if (AreKeyTimesSortedAndFinite(keys))
            {
                if (safeTime <= keys.front().time)
                {
                    outIdx0 = 0;
                    outIdx1 = 0;
                    return true;
                }
                if (safeTime >= keys.back().time)
                {
                    outIdx0 = keys.size() - 1;
                    outIdx1 = keys.size() - 1;
                    return true;
                }

                const auto upperIt = std::upper_bound(keys.begin(), keys.end(), safeTime,
                                                      [](float t, const KeyT& key) { return t < key.time; });
                const size_t hi = static_cast<size_t>(upperIt - keys.begin());
                const size_t lo = (hi > 0) ? (hi - 1) : 0;
                outIdx0 = lo;
                outIdx1 = (hi < keys.size()) ? hi : lo;

                const float span = keys[outIdx1].time - keys[outIdx0].time;
                if (std::isfinite(span) && span > kCoincidentKeyEpsilon)
                {
                    const float rawAlpha = (safeTime - keys[outIdx0].time) / span;
                    outAlpha = std::isfinite(rawAlpha) ? std::clamp(rawAlpha, 0.0f, 1.0f) : 0.0f;
                }
                else
                {
                    outIdx1 = outIdx0;
                    outAlpha = 0.0f;
                }
                return true;
            }

            // Fallback for unsorted or partially non-finite keyframe timestamps:
            // scan finite keys in O(n) without binary-search underflow or out-of-bounds access.
            bool anyFinite = false;
            size_t minIdx = 0;
            size_t maxIdx = 0;
            bool hasLo = false;
            bool hasHi = false;
            size_t bestLo = 0;
            size_t bestHi = 0;

            for (size_t i = 0; i < keys.size(); ++i)
            {
                const float kt = keys[i].time;
                if (!std::isfinite(kt))
                {
                    continue;
                }

                if (!anyFinite)
                {
                    anyFinite = true;
                    minIdx = i;
                    maxIdx = i;
                }
                else
                {
                    if (kt < keys[minIdx].time)
                    {
                        minIdx = i;
                    }
                    if (kt >= keys[maxIdx].time)
                    {
                        maxIdx = i;
                    }
                }

                if (kt <= safeTime)
                {
                    if (!hasLo || kt >= keys[bestLo].time)
                    {
                        hasLo = true;
                        bestLo = i;
                    }
                }
                else
                {
                    if (!hasHi || kt < keys[bestHi].time)
                    {
                        hasHi = true;
                        bestHi = i;
                    }
                }
            }

            if (!anyFinite)
            {
                outIdx0 = 0;
                outIdx1 = 0;
                outAlpha = 0.0f;
                return true;
            }
            if (!hasLo)
            {
                outIdx0 = minIdx;
                outIdx1 = minIdx;
                return true;
            }
            if (!hasHi)
            {
                outIdx0 = maxIdx;
                outIdx1 = maxIdx;
                return true;
            }

            outIdx0 = bestLo;
            outIdx1 = bestHi;
            const float span = keys[outIdx1].time - keys[outIdx0].time;
            if (std::isfinite(span) && span > kCoincidentKeyEpsilon)
            {
                const float rawAlpha = (safeTime - keys[outIdx0].time) / span;
                outAlpha = std::isfinite(rawAlpha) ? std::clamp(rawAlpha, 0.0f, 1.0f) : 0.0f;
            }
            else
            {
                outIdx1 = outIdx0;
                outAlpha = 0.0f;
            }
            return true;
        }
    } // namespace

    // ============================================================================
    // BoneAnimation — Keyframe Interpolation
    // ============================================================================

    XMFLOAT3 BoneAnimation::InterpolatePosition(float time) const
    {
        size_t idx0 = 0;
        size_t idx1 = 0;
        float alpha = 0.0f;
        if (!TryBracketKeyframes(positionKeys, time, idx0, idx1, alpha))
        {
            return {0.0f, 0.0f, 0.0f};
        }

        const XMFLOAT3 p0 = SanitizePositionVec3(positionKeys[idx0].value);
        if (idx0 == idx1 || alpha <= 0.0f)
        {
            return p0;
        }

        const XMFLOAT3 p1 = SanitizePositionVec3(positionKeys[idx1].value);
        XMVECTOR v0 = XMLoadFloat3(&p0);
        XMVECTOR v1 = XMLoadFloat3(&p1);
        XMFLOAT3 result{};
        XMStoreFloat3(&result, XMVectorLerp(v0, v1, alpha));
        return SanitizePositionVec3(result);
    }

    XMFLOAT4 BoneAnimation::InterpolateRotation(float time) const
    {
        size_t idx0 = 0;
        size_t idx1 = 0;
        float alpha = 0.0f;
        if (!TryBracketKeyframes(rotationKeys, time, idx0, idx1, alpha))
        {
            return {0.0f, 0.0f, 0.0f, 1.0f};
        }

        const XMFLOAT4 r0 = SanitizeQuaternion(rotationKeys[idx0].value);
        if (idx0 == idx1 || alpha <= 0.0f)
        {
            return r0;
        }

        const XMFLOAT4 r1 = SanitizeQuaternion(rotationKeys[idx1].value);
        XMVECTOR q0 = XMLoadFloat4(&r0);
        XMVECTOR q1 = XMLoadFloat4(&r1);
        XMFLOAT4 result{};
        XMStoreFloat4(&result, XMQuaternionSlerp(q0, Detail::AlignHemisphere(q0, q1), alpha));
        return SanitizeQuaternion(result);
    }

    XMFLOAT3 BoneAnimation::InterpolateScale(float time) const
    {
        size_t idx0 = 0;
        size_t idx1 = 0;
        float alpha = 0.0f;
        if (!TryBracketKeyframes(scaleKeys, time, idx0, idx1, alpha))
        {
            return {1.0f, 1.0f, 1.0f};
        }

        const XMFLOAT3 s0 = SanitizeScaleVec3(scaleKeys[idx0].value);
        if (idx0 == idx1 || alpha <= 0.0f)
        {
            return s0;
        }

        const XMFLOAT3 s1 = SanitizeScaleVec3(scaleKeys[idx1].value);
        XMVECTOR v0 = XMLoadFloat3(&s0);
        XMVECTOR v1 = XMLoadFloat3(&s1);
        XMFLOAT3 result{};
        XMStoreFloat3(&result, XMVectorLerp(v0, v1, alpha));
        return SanitizeScaleVec3(result);
    }

    // ============================================================================
    // AnimationEvaluator — Clip Sampling, Blending, Skinning
    // ============================================================================

    void AnimationEvaluator::SampleClip(const AnimationClip& clip, const Skeleton& skeleton, float time,
                                        std::vector<XMFLOAT4X4>& outLocalTransforms)
    {
        const size_t boneCount = skeleton.bones.size();
        SPARK_LOG_TRACE(Spark::LogCategory::Animation, "SampleClip: '%s' at t=%.3f (%zu bones, %zu channels)",
                        clip.name.c_str(), time, boneCount, clip.channels.size());
        outLocalTransforms.resize(boneCount);
        if (boneCount == 0)
        {
            return;
        }

        // Initialize with sanitized bind pose
        for (size_t i = 0; i < boneCount; ++i)
        {
            outLocalTransforms[i] = SanitizeMatrixOrIdentity(skeleton.bones[i].localBindPose);
        }

        if (clip.channels.empty())
        {
            return;
        }

        // Sanitize and wrap/clamp sample time without division by zero on zero/negative duration clips
        float animTime = std::isfinite(time) ? time : 0.0f;
        if (std::isfinite(clip.duration) && clip.duration > 0.0f)
        {
            if (clip.loop)
            {
                animTime = std::fmod(animTime, clip.duration);
                if (!std::isfinite(animTime))
                {
                    animTime = 0.0f;
                }
                else if (animTime < 0.0f)
                {
                    animTime += clip.duration;
                }
            }
            else
            {
                animTime = std::clamp(animTime, 0.0f, clip.duration);
            }
        }
        else if (!std::isfinite(clip.duration) || clip.duration < 0.0f || clip.loop)
        {
            animTime = 0.0f;
        }
        else
        {
            animTime = (std::max)(0.0f, animTime);
        }

        // Sample each channel
        for (const auto& channel : clip.channels)
        {
            int32_t boneIdx = channel.boneIndex;
            if (boneIdx < 0)
            {
                boneIdx = skeleton.FindBone(channel.boneName);
                if (boneIdx < 0)
                {
                    continue;
                }
            }
            // A cached channel.boneIndex may outlive the skeleton that produced it
            // (retargeting, runtime skeleton swap, corrupted clip data). Bounds-check
            // against the current outLocalTransforms size before indexing.
            if (static_cast<size_t>(boneIdx) >= outLocalTransforms.size())
            {
                continue;
            }

            const XMFLOAT3 pos = channel.InterpolatePosition(animTime);
            const XMFLOAT4 rot = channel.InterpolateRotation(animTime);
            const XMFLOAT3 scl = channel.InterpolateScale(animTime);

            const XMMATRIX S = XMMatrixScaling(scl.x, scl.y, scl.z);
            const XMMATRIX R = XMMatrixRotationQuaternion(XMLoadFloat4(&rot));
            const XMMATRIX T = XMMatrixTranslation(pos.x, pos.y, pos.z);
            const XMMATRIX local = S * R * T;

            XMFLOAT4X4 stored{};
            XMStoreFloat4x4(&stored, local);
            outLocalTransforms[boneIdx] = SanitizeMatrixOrIdentity(stored);
        }
    }

    void AnimationEvaluator::BlendTransforms(const std::vector<XMFLOAT4X4>& a, const std::vector<XMFLOAT4X4>& b,
                                             float blendFactor, std::vector<XMFLOAT4X4>& outResult)
    {
        const float safeFactor = std::isfinite(blendFactor) ? std::clamp(blendFactor, 0.0f, 1.0f) : 0.0f;
        SPARK_LOG_TRACE(Spark::LogCategory::Animation, "BlendTransforms: factor=%.3f", safeFactor);
        const size_t count = (std::min)(a.size(), b.size());
        outResult.resize(count);

        if (safeFactor <= kMinTotalBlendWeight)
        {
            for (size_t i = 0; i < count; ++i)
            {
                outResult[i] = SanitizeMatrixOrIdentity(a[i]);
            }
            return;
        }
        if (safeFactor >= 1.0f - kMinTotalBlendWeight)
        {
            for (size_t i = 0; i < count; ++i)
            {
                outResult[i] = SanitizeMatrixOrIdentity(b[i]);
            }
            return;
        }

        for (size_t i = 0; i < count; ++i)
        {
            XMFLOAT3 sA{};
            XMFLOAT4 rA{};
            XMFLOAT3 tA{};
            XMFLOAT3 sB{};
            XMFLOAT4 rB{};
            XMFLOAT3 tB{};
            const bool okA = TryDecomposeTRS(a[i], sA, rA, tA);
            const bool okB = TryDecomposeTRS(b[i], sB, rB, tB);
            if (!okA && !okB)
            {
                outResult[i] = MakeIdentityFloat4x4();
                continue;
            }
            if (!okB)
            {
                outResult[i] = SanitizeMatrixOrIdentity(a[i]);
                continue;
            }
            if (!okA)
            {
                outResult[i] = SanitizeMatrixOrIdentity(b[i]);
                continue;
            }

            const XMVECTOR s = XMVectorLerp(XMLoadFloat3(&sA), XMLoadFloat3(&sB), safeFactor);
            const XMVECTOR qA = XMLoadFloat4(&rA);
            const XMVECTOR qB = Detail::AlignHemisphere(qA, XMLoadFloat4(&rB));
            const XMVECTOR r = SanitizeQuaternionVec(XMQuaternionSlerp(qA, qB, safeFactor));
            const XMVECTOR t = XMVectorLerp(XMLoadFloat3(&tA), XMLoadFloat3(&tB), safeFactor);

            const XMMATRIX result =
                XMMatrixScalingFromVector(s) * XMMatrixRotationQuaternion(r) * XMMatrixTranslationFromVector(t);
            XMFLOAT4X4 stored{};
            XMStoreFloat4x4(&stored, result);
            outResult[i] = SanitizeMatrixOrIdentity(stored);
        }
    }

    void AnimationEvaluator::BlendWeightedTransforms(const std::vector<XMFLOAT4X4>& basePose,
                                                     const std::vector<std::vector<XMFLOAT4X4>>& poses,
                                                     const std::vector<float>& weights,
                                                     std::vector<XMFLOAT4X4>& outResult)
    {
        const size_t boneCount = basePose.size();
        outResult.resize(boneCount);
        if (boneCount == 0)
        {
            return;
        }

        const size_t entryCount = (std::min)(poses.size(), weights.size());
        struct ActiveEntry
        {
            size_t poseIndex = 0;
            float weight = 0.0f;
        };
        thread_local std::vector<ActiveEntry> activeEntries;
        activeEntries.clear();

        double positiveSum = 0.0;
        for (size_t i = 0; i < entryCount; ++i)
        {
            const float w = weights[i];
            if (!std::isfinite(w) || w <= 0.0f || poses[i].size() < boneCount)
            {
                continue;
            }
            activeEntries.push_back({i, w});
            positiveSum += static_cast<double>(w);
        }

        if (activeEntries.empty() || !std::isfinite(positiveSum) ||
            positiveSum <= static_cast<double>(kMinTotalBlendWeight))
        {
            for (size_t b = 0; b < boneCount; ++b)
            {
                outResult[b] = SanitizeMatrixOrIdentity(basePose[b]);
            }
            return;
        }

        for (auto& entry : activeEntries)
        {
            // Divide in double before narrowing: the reciprocal can underflow for large totals.
            entry.weight = static_cast<float>(static_cast<double>(entry.weight) / positiveSum);
        }

        if (activeEntries.size() == 1)
        {
            const auto& solePose = poses[activeEntries[0].poseIndex];
            for (size_t b = 0; b < boneCount; ++b)
            {
                outResult[b] = SanitizeMatrixOrIdentity(solePose[b]);
            }
            return;
        }

        for (size_t b = 0; b < boneCount; ++b)
        {
            XMFLOAT3 accumScale{0.0f, 0.0f, 0.0f};
            XMFLOAT3 accumTrans{0.0f, 0.0f, 0.0f};
            XMVECTOR accumRot = XMQuaternionIdentity();
            float cumulativeWeight = 0.0f;

            for (size_t k = 0; k < activeEntries.size(); ++k)
            {
                const float w = activeEntries[k].weight;
                if (w <= 0.0f)
                {
                    continue;
                }
                XMFLOAT3 s{};
                XMFLOAT4 r{};
                XMFLOAT3 t{};
                if (!TryDecomposeTRS(poses[activeEntries[k].poseIndex][b], s, r, t))
                {
                    TryDecomposeTRS(basePose[b], s, r, t);
                }

                accumScale.x += s.x * w;
                accumScale.y += s.y * w;
                accumScale.z += s.z * w;
                accumTrans.x += t.x * w;
                accumTrans.y += t.y * w;
                accumTrans.z += t.z * w;

                cumulativeWeight += w;
                const XMVECTOR qCurrent = XMLoadFloat4(&r);
                if (k == 0 || cumulativeWeight <= kMinTotalBlendWeight)
                {
                    accumRot = qCurrent;
                }
                else
                {
                    const float slerpAlpha = std::clamp(w / cumulativeWeight, 0.0f, 1.0f);
                    const XMVECTOR aligned = Detail::AlignHemisphere(accumRot, qCurrent);
                    accumRot = SanitizeQuaternionVec(XMQuaternionSlerp(accumRot, aligned, slerpAlpha));
                }
            }

            const XMFLOAT3 cleanScale = SanitizeScaleVec3(accumScale);
            const XMFLOAT3 cleanTrans = SanitizePositionVec3(accumTrans);
            const XMVECTOR cleanRot = SanitizeQuaternionVec(accumRot);

            const XMMATRIX composed = XMMatrixScaling(cleanScale.x, cleanScale.y, cleanScale.z) *
                                      XMMatrixRotationQuaternion(cleanRot) *
                                      XMMatrixTranslation(cleanTrans.x, cleanTrans.y, cleanTrans.z);
            XMFLOAT4X4 stored{};
            XMStoreFloat4x4(&stored, composed);
            outResult[b] = SanitizeMatrixOrIdentity(stored);
        }
    }

    void AnimationEvaluator::ComputeSkinningMatrices(const Skeleton& skeleton,
                                                     const std::vector<XMFLOAT4X4>& localTransforms,
                                                     std::vector<XMFLOAT4X4>& outFinalTransforms)
    {
        const size_t boneCount = skeleton.bones.size();
        SPARK_LOG_TRACE(Spark::LogCategory::Animation, "ComputeSkinningMatrices: %zu bones", boneCount);
        outFinalTransforms.resize(boneCount);
        if (boneCount == 0)
        {
            return;
        }

        // Reuse thread-local scratch buffer across frames to avoid per-tick heap allocations.
        thread_local std::vector<XMMATRIX> globalTransforms;
        thread_local std::vector<uint8_t> state; // 0 = unvisited, 1 = visiting, 2 = resolved
        thread_local std::vector<size_t> chain;
        globalTransforms.resize(boneCount);
        state.assign(boneCount, 0);
        chain.clear();

        for (size_t i = 0; i < boneCount; ++i)
        {
            // Follow unresolved parents iteratively, then compose back down the chain.
            // A back edge points to a visiting bone, so the cycle breaks at that local pose.
            size_t b = i;
            while (b < boneCount && state[b] == 0)
            {
                state[b] = 1;
                chain.push_back(b);
                b = static_cast<size_t>(skeleton.bones[b].parentIndex);
            }
            while (!chain.empty())
            {
                b = chain.back();
                chain.pop_back();
                const XMFLOAT4X4 safeLocal = SanitizeMatrixOrIdentity(
                    b < localTransforms.size() ? localTransforms[b] : skeleton.bones[b].localBindPose);
                const XMMATRIX local = XMLoadFloat4x4(&safeLocal);
                const size_t parent = static_cast<size_t>(skeleton.bones[b].parentIndex);
                globalTransforms[b] =
                    (parent < boneCount && state[parent] == 2) ? local * globalTransforms[parent] : local;
                state[b] = 2;
            }
        }

        // Multiply by offset (inverse bind pose) to get final skinning matrices
        for (size_t i = 0; i < boneCount; ++i)
        {
            const XMFLOAT4X4 safeOffset = SanitizeMatrixOrIdentity(skeleton.bones[i].offsetMatrix);
            const XMMATRIX offset = XMLoadFloat4x4(&safeOffset);
            const XMMATRIX finalMat = offset * globalTransforms[i];
            XMFLOAT4X4 stored{};
            XMStoreFloat4x4(&stored, finalMat);
            outFinalTransforms[i] = SanitizeMatrixOrIdentity(stored);
        }
    }

} // namespace Spark::Animation
