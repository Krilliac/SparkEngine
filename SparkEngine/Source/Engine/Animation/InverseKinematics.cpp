/**
 * @file InverseKinematics.cpp
 * @brief IK solver implementations — TwoBoneIK, LookAtIK (FABRIK lives in InverseKinematicsFABRIK.cpp)
 *
 * Extracted from AnimationSystem.cpp to keep each file focused on a single responsibility.
 */
#include "../../Core/Platform.h"
#include "AnimationSystem.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <new>
#include <stdexcept>

using namespace DirectX;
namespace Spark::Animation
{
    namespace
    {
        constexpr float kMinBoneLength = 1.0e-5f;
        constexpr float kMinDirLenSq = 1.0e-12f;

        bool IsFiniteIKVec3(const XMFLOAT3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        bool IsFiniteIKMatrix(const XMFLOAT4X4& mat) noexcept
        {
            for (const auto& row : mat.m)
            {
                for (float value : row)
                {
                    if (!std::isfinite(value))
                    {
                        return false;
                    }
                }
            }
            return true;
        }

        XMVECTOR SafeNormalizeIKQuat(XMVECTOR q) noexcept
        {
            XMFLOAT4 f{};
            XMStoreFloat4(&f, q);
            if (!std::isfinite(f.x) || !std::isfinite(f.y) || !std::isfinite(f.z) || !std::isfinite(f.w))
            {
                return XMQuaternionIdentity();
            }
            const double lenSq = static_cast<double>(f.x) * f.x + static_cast<double>(f.y) * f.y +
                                 static_cast<double>(f.z) * f.z + static_cast<double>(f.w) * f.w;
            if (!std::isfinite(lenSq) || lenSq <= 1.0e-12)
            {
                return XMQuaternionIdentity();
            }
            const auto invLen = static_cast<float>(1.0 / std::sqrt(lenSq));
            return XMVectorSet(f.x * invLen, f.y * invLen, f.z * invLen, f.w * invLen);
        }

        bool HasSkeletonParentCycle(const Skeleton& skeleton) noexcept
        {
            const size_t boneCount = skeleton.bones.size();
            thread_local std::vector<uint8_t> visitState;
            // An unverified parent graph must not enter the solver. Limit recovery to
            // allocation and size failures when growing the per-thread scratch space.
            try
            {
                visitState.assign(boneCount, 0u);
            }
            catch (const std::bad_alloc&)
            {
                return true;
            }
            catch (const std::length_error&)
            {
                return true;
            }

            for (size_t start = 0; start < boneCount; ++start)
            {
                if (visitState[start] != 0u)
                {
                    continue;
                }
                size_t curr = start;
                while (true)
                {
                    if (visitState[curr] == 1u)
                    {
                        return true;
                    }
                    if (visitState[curr] == 2u)
                    {
                        break;
                    }
                    visitState[curr] = 1u;
                    const int32_t parentIdx = skeleton.bones[curr].parentIndex;
                    if (parentIdx < 0 || static_cast<size_t>(parentIdx) >= boneCount)
                    {
                        break;
                    }
                    curr = static_cast<size_t>(parentIdx);
                }

                curr = start;
                while (visitState[curr] == 1u)
                {
                    visitState[curr] = 2u;
                    const int32_t parentIdx = skeleton.bones[curr].parentIndex;
                    if (parentIdx < 0 || static_cast<size_t>(parentIdx) >= boneCount)
                    {
                        break;
                    }
                    curr = static_cast<size_t>(parentIdx);
                }
            }
            return false;
        }

        void ResolveIKBoneGlobal(size_t idx, const Skeleton& skeleton, const std::vector<XMFLOAT4X4>& localTransforms,
                                 std::vector<XMMATRIX>& globalTransforms, std::vector<uint8_t>& state) noexcept
        {
            const size_t boneCount = skeleton.bones.size();
            if (state[idx] == 2u)
            {
                return;
            }
            const XMMATRIX local =
                IsFiniteIKMatrix(localTransforms[idx]) ? XMLoadFloat4x4(&localTransforms[idx]) : XMMatrixIdentity();
            if (state[idx] == 1u)
            {
                globalTransforms[idx] = local;
                state[idx] = 2u;
                return;
            }
            state[idx] = 1u;
            const int32_t parentIdx = skeleton.bones[idx].parentIndex;
            if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount && static_cast<size_t>(parentIdx) != idx)
            {
                ResolveIKBoneGlobal(static_cast<size_t>(parentIdx), skeleton, localTransforms, globalTransforms, state);
                globalTransforms[idx] = local * globalTransforms[parentIdx];
            }
            else
            {
                globalTransforms[idx] = local;
            }
            state[idx] = 2u;
        }

        void ComputeGlobalTransforms(const Skeleton& skeleton, const std::vector<XMFLOAT4X4>& localTransforms,
                                     std::vector<XMMATRIX>& globalTransforms)
        {
            const size_t boneCount = skeleton.bones.size();
            globalTransforms.resize(boneCount);
            thread_local std::vector<uint8_t> state;
            state.assign(boneCount, 0u);

            for (size_t i = 0; i < boneCount; ++i)
            {
                if (state[i] != 2u)
                {
                    ResolveIKBoneGlobal(i, skeleton, localTransforms, globalTransforms, state);
                }
            }
        }

        /// Apply a world-space delta rotation to a bone's local transform in parent-bone
        /// local space (row-vector convention: localLinear * parentLinear * worldDelta * inv(parentLinear)),
        /// preserving the bone's local translation and scale.
        void ApplyWorldDeltaRotationToBone(std::vector<XMFLOAT4X4>& localTransforms,
                                           const std::vector<XMMATRIX>& globalTransforms, const Skeleton& skeleton,
                                           int32_t boneIdx, XMMATRIX worldDeltaRot)
        {
            const size_t boneCount = skeleton.bones.size();
            XMMATRIX boneLocal = XMLoadFloat4x4(&localTransforms[boneIdx]);
            XMVECTOR localPos = boneLocal.r[3];
            XMMATRIX localLinear = boneLocal;
            localLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);

            int32_t parentIdx = skeleton.bones[boneIdx].parentIndex;
            XMMATRIX newLocal;
            if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
            {
                XMMATRIX parentLinear = globalTransforms[parentIdx];
                parentLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                XMVECTOR det{};
                XMMATRIX parentLinearInv = XMMatrixInverse(&det, parentLinear);
                if (!std::isfinite(XMVectorGetX(det)) || std::fabs(XMVectorGetX(det)) < 1e-10f)
                {
                    return;
                }
                newLocal = localLinear * parentLinear * worldDeltaRot * parentLinearInv;
            }
            else
            {
                newLocal = localLinear * worldDeltaRot;
            }

            newLocal.r[3] = localPos;
            XMFLOAT4X4 stored{};
            XMStoreFloat4x4(&stored, newLocal);
            if (IsFiniteIKMatrix(stored))
            {
                localTransforms[boneIdx] = stored;
            }
        }

        XMMATRIX BuildRotationBetweenUnitDirs(XMVECTOR fromUnit, XMVECTOR toUnit, float weightScale, bool& hasRotation)
        {
            hasRotation = false;
            const float rawDot = XMVectorGetX(XMVector3Dot(fromUnit, toUnit));
            if (!std::isfinite(rawDot) || !std::isfinite(weightScale))
            {
                return XMMatrixIdentity();
            }
            const float dot = std::clamp(rawDot, -1.0f, 1.0f);
            XMVECTOR axis = XMVector3Cross(fromUnit, toUnit);
            const float axisLenSq = XMVectorGetX(XMVector3LengthSq(axis));

            if (std::isfinite(axisLenSq) && axisLenSq > 1e-10f)
            {
                const float angle = std::acos(dot) * weightScale;
                if (std::isfinite(angle) && std::fabs(angle) > 1e-7f)
                {
                    hasRotation = true;
                    return XMMatrixRotationAxis(XMVector3Normalize(axis), angle);
                }
                return XMMatrixIdentity();
            }

            if (dot < -0.9999f)
            {
                // 180-degree opposite directions: pick a deterministic perpendicular axis
                XMVECTOR perp = XMVector3Cross(fromUnit, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
                if (!(XMVectorGetX(XMVector3LengthSq(perp)) >= 1e-6f))
                {
                    perp = XMVector3Cross(fromUnit, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
                }
                if (XMVectorGetX(XMVector3LengthSq(perp)) >= 1e-6f)
                {
                    hasRotation = true;
                    return XMMatrixRotationAxis(XMVector3Normalize(perp), XM_PI * weightScale);
                }
            }

            return XMMatrixIdentity();
        }
    } // namespace

    void AnimationEvaluator::SolveTwoBoneIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                            const IKChain& chain)
    {
        if (!chain.enabled || !std::isfinite(chain.weight) || chain.weight <= 0.0f || chain.boneIndices.size() < 3)
        {
            return;
        }
        if (!IsFiniteIKVec3(chain.targetPosition) || !IsFiniteIKVec3(chain.poleVector))
        {
            return;
        }

        const size_t boneCount = skeleton.bones.size();
        if (boneCount == 0 || localTransforms.size() < boneCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "TwoBoneIK: localTransforms size (%zu) smaller than skeleton bone count (%zu)",
                           localTransforms.size(), boneCount);
            return;
        }

        const int32_t rootIdx = chain.boneIndices[0];
        const int32_t midIdx = chain.boneIndices[1];
        const int32_t endIdx = chain.boneIndices[2];

        if (rootIdx < 0 || midIdx < 0 || endIdx < 0)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "TwoBoneIK: negative bone index in chain (root=%d mid=%d end=%d)", rootIdx, midIdx, endIdx);
            return;
        }
        if (static_cast<size_t>(rootIdx) >= boneCount || static_cast<size_t>(midIdx) >= boneCount ||
            static_cast<size_t>(endIdx) >= boneCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "TwoBoneIK: bone index out of range (root=%d mid=%d end=%d, count=%zu)", rootIdx, midIdx,
                           endIdx, boneCount);
            return;
        }
        if (rootIdx == midIdx || midIdx == endIdx || rootIdx == endIdx || HasSkeletonParentCycle(skeleton))
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "TwoBoneIK: duplicate or cyclic joint chain rejected (root=%d mid=%d end=%d)", rootIdx,
                           midIdx, endIdx);
            return;
        }
        if (!IsFiniteIKMatrix(localTransforms[rootIdx]) || !IsFiniteIKMatrix(localTransforms[midIdx]) ||
            !IsFiniteIKMatrix(localTransforms[endIdx]))
        {
            return;
        }

        const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);
        const XMFLOAT4X4 savedRoot = localTransforms[rootIdx];
        const XMFLOAT4X4 savedMid = localTransforms[midIdx];
        const XMFLOAT4X4 savedEnd = localTransforms[endIdx];

        // Step 1: Compute world (global) transforms for all bones using thread-local scratch buffer
        thread_local std::vector<XMMATRIX> globalTransforms;
        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        XMVECTOR rootPos = globalTransforms[rootIdx].r[3];
        XMVECTOR midPos = globalTransforms[midIdx].r[3];
        XMVECTOR endPos = globalTransforms[endIdx].r[3];
        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR poleVec = XMLoadFloat3(&chain.poleVector);

        const float upperLen = XMVectorGetX(XMVector3Length(XMVectorSubtract(midPos, rootPos)));
        const float lowerLen = XMVectorGetX(XMVector3Length(XMVectorSubtract(endPos, midPos)));

        if (!std::isfinite(upperLen) || !std::isfinite(lowerLen) || upperLen < kMinBoneLength ||
            lowerLen < kMinBoneLength)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation, "TwoBoneIK: degenerate bone lengths (upper=%.6f lower=%.6f)",
                           upperLen, lowerLen);
            return;
        }

        XMVECTOR rootToTarget = XMVectorSubtract(target, rootPos);
        const float targetDist = XMVectorGetX(XMVector3Length(rootToTarget));
        if (!std::isfinite(targetDist) || targetDist < kMinBoneLength)
        {
            return;
        }

        const float beforeError = XMVectorGetX(XMVector3Length(XMVectorSubtract(endPos, target)));

        // Clamp target distance to strictly positive reachable range so the cosine law stays valid
        const float reachMargin = (std::min)(1.0e-4f, 0.25f * (std::min)(upperLen, lowerLen));
        const float maxReach = (std::max)(kMinBoneLength, upperLen + lowerLen - reachMargin);
        float minReach = (std::max)(kMinBoneLength, std::fabs(upperLen - lowerLen) + reachMargin);
        if (minReach > maxReach)
        {
            minReach = maxReach;
        }
        const float clampedDist = (std::max)(kMinBoneLength, std::clamp(targetDist, minReach, maxReach));

        // Step 2: Cosine law for angle at root (strictly clamped to [-1, 1])
        const float denom = 2.0f * upperLen * clampedDist;
        if (!std::isfinite(denom) || denom <= kMinDirLenSq)
        {
            return;
        }
        float cosAngleRoot = (upperLen * upperLen + clampedDist * clampedDist - lowerLen * lowerLen) / denom;
        if (!std::isfinite(cosAngleRoot))
        {
            return;
        }
        cosAngleRoot = std::clamp(cosAngleRoot, -1.0f, 1.0f);
        const float angleAtRoot = std::acos(cosAngleRoot);

        // Step 3: IK plane from pole vector (with orthogonal fallback when pole/target are collinear)
        XMVECTOR targetDir = XMVector3Normalize(rootToTarget);

        XMVECTOR poleDir = XMVectorSubtract(poleVec, rootPos);
        const float poleDot = XMVectorGetX(XMVector3Dot(poleDir, targetDir));
        XMVECTOR poleOnPlane = XMVectorSubtract(poleDir, XMVectorScale(targetDir, poleDot));
        const float poleOnPlaneLen = XMVectorGetX(XMVector3Length(poleOnPlane));

        XMVECTOR bendAxis;
        if (std::isfinite(poleOnPlaneLen) && poleOnPlaneLen > 1e-6f)
        {
            bendAxis = XMVector3Normalize(poleOnPlane);
        }
        else
        {
            XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
            bendAxis = XMVector3Cross(targetDir, up);
            if (!(XMVectorGetX(XMVector3LengthSq(bendAxis)) >= 1e-6f))
            {
                up = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
                bendAxis = XMVector3Cross(targetDir, up);
            }
            if (!(XMVectorGetX(XMVector3LengthSq(bendAxis)) >= 1e-6f))
            {
                return;
            }
            bendAxis = XMVector3Normalize(bendAxis);
        }

        XMVECTOR planeNormalRaw = XMVector3Cross(targetDir, bendAxis);
        if (!(XMVectorGetX(XMVector3LengthSq(planeNormalRaw)) >= kMinDirLenSq))
        {
            return;
        }
        XMVECTOR ikPlaneNormal = XMVector3Normalize(planeNormalRaw);

        // Step 4: Desired mid-joint world position
        XMMATRIX rootRot = XMMatrixRotationAxis(ikPlaneNormal, angleAtRoot);
        XMVECTOR upperDirRaw = XMVector3TransformNormal(targetDir, rootRot);
        if (!(XMVectorGetX(XMVector3LengthSq(upperDirRaw)) >= kMinDirLenSq))
        {
            return;
        }
        XMVECTOR upperDir = XMVector3Normalize(upperDirRaw);
        XMVECTOR desiredMidPos = XMVectorAdd(rootPos, XMVectorScale(upperDir, upperLen));

        // Step 5: Rotate root bone in parent-bone local space
        XMVECTOR currentRootToMidRaw = XMVectorSubtract(midPos, rootPos);
        XMVECTOR desiredRootToMidRaw = XMVectorSubtract(desiredMidPos, rootPos);
        if (XMVectorGetX(XMVector3LengthSq(currentRootToMidRaw)) > kMinDirLenSq &&
            XMVectorGetX(XMVector3LengthSq(desiredRootToMidRaw)) > kMinDirLenSq)
        {
            XMVECTOR currentRootToMid = XMVector3Normalize(currentRootToMidRaw);
            XMVECTOR desiredRootToMid = XMVector3Normalize(desiredRootToMidRaw);

            bool hasRootRot = false;
            XMMATRIX rootDeltaRot = BuildRotationBetweenUnitDirs(currentRootToMid, desiredRootToMid, 1.0f, hasRootRot);
            if (hasRootRot)
            {
                ApplyWorldDeltaRotationToBone(localTransforms, globalTransforms, skeleton, rootIdx, rootDeltaRot);
            }
        }

        // Step 6: Re-propagate global transforms after root modification
        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        // Step 7: Rotate mid bone using updated end-effector world position
        XMVECTOR newMidPos = globalTransforms[midIdx].r[3];
        XMVECTOR newEndPos = globalTransforms[endIdx].r[3];
        XMVECTOR currentMidToEndRaw = XMVectorSubtract(newEndPos, newMidPos);
        XMVECTOR desiredMidToEndRaw = XMVectorSubtract(target, newMidPos);

        if (XMVectorGetX(XMVector3LengthSq(currentMidToEndRaw)) > kMinDirLenSq &&
            XMVectorGetX(XMVector3LengthSq(desiredMidToEndRaw)) > kMinDirLenSq)
        {
            XMVECTOR currentMidToEnd = XMVector3Normalize(currentMidToEndRaw);
            XMVECTOR desiredMidToEnd = XMVector3Normalize(desiredMidToEndRaw);

            bool hasMidRot = false;
            XMMATRIX midDeltaRot = BuildRotationBetweenUnitDirs(currentMidToEnd, desiredMidToEnd, 1.0f, hasMidRot);
            if (hasMidRot)
            {
                ApplyWorldDeltaRotationToBone(localTransforms, globalTransforms, skeleton, midIdx, midDeltaRot);
            }
        }

        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        const float afterError = XMVectorGetX(XMVector3Length(XMVectorSubtract(globalTransforms[endIdx].r[3], target)));
        if (std::isfinite(beforeError) && std::isfinite(afterError) && beforeError > 1.0e-4f &&
            afterError >= beforeError)
        {
            auto setWorldTranslation = [&](int32_t boneIdx, XMVECTOR worldPosition)
            {
                XMMATRIX local = XMLoadFloat4x4(&localTransforms[boneIdx]);
                int32_t parentIdx = skeleton.bones[boneIdx].parentIndex;
                XMVECTOR localPosition = worldPosition;
                if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
                {
                    XMVECTOR det{};
                    XMMATRIX parentInv = XMMatrixInverse(&det, globalTransforms[parentIdx]);
                    if (std::isfinite(XMVectorGetX(det)) && std::fabs(XMVectorGetX(det)) >= 1e-10f)
                    {
                        localPosition = XMVector3TransformCoord(worldPosition, parentInv);
                    }
                }
                local.r[3] = XMVectorSet(XMVectorGetX(localPosition), XMVectorGetY(localPosition),
                                         XMVectorGetZ(localPosition), 1.0f);
                XMFLOAT4X4 stored{};
                XMStoreFloat4x4(&stored, local);
                if (IsFiniteIKMatrix(stored))
                {
                    localTransforms[boneIdx] = stored;
                }
            };

            XMVECTOR desiredEndPos = targetDist <= (upperLen + lowerLen)
                                         ? target
                                         : XMVectorAdd(rootPos, XMVectorScale(targetDir, upperLen + lowerLen));
            setWorldTranslation(midIdx, desiredMidPos);
            ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);
            setWorldTranslation(endIdx, desiredEndPos);
        }

        // Apply weight when called directly with weight < 1.0f
        if (clampedWeight < 1.0f)
        {
            const std::pair<int32_t, const XMFLOAT4X4*> savedTriplet[3] = {
                {rootIdx, &savedRoot}, {midIdx, &savedMid}, {endIdx, &savedEnd}};
            for (const auto& [boneIdx, savedPtr] : savedTriplet)
            {
                XMMATRIX mPre = XMLoadFloat4x4(savedPtr);
                XMMATRIX mPost = XMLoadFloat4x4(&localTransforms[boneIdx]);
                XMVECTOR sPre{};
                XMVECTOR rPre{};
                XMVECTOR tPre{};
                XMVECTOR sPost{};
                XMVECTOR rPost{};
                XMVECTOR tPost{};
                if (!XMMatrixDecompose(&sPre, &rPre, &tPre, mPre) || !XMMatrixDecompose(&sPost, &rPost, &tPost, mPost))
                {
                    continue;
                }
                rPre = SafeNormalizeIKQuat(rPre);
                rPost = SafeNormalizeIKQuat(rPost);

                XMVECTOR s = XMVectorLerp(sPre, sPost, clampedWeight);
                XMVECTOR r = SafeNormalizeIKQuat(XMQuaternionSlerp(rPre, rPost, clampedWeight));
                XMVECTOR t = XMVectorLerp(tPre, tPost, clampedWeight);
                XMFLOAT4X4 blended{};
                XMStoreFloat4x4(&blended, XMMatrixScalingFromVector(s) * XMMatrixRotationQuaternion(r) *
                                              XMMatrixTranslationFromVector(t));
                if (IsFiniteIKMatrix(blended))
                {
                    localTransforms[boneIdx] = blended;
                }
            }
        }

        if (!IsFiniteIKMatrix(localTransforms[rootIdx]) || !IsFiniteIKMatrix(localTransforms[midIdx]) ||
            !IsFiniteIKMatrix(localTransforms[endIdx]))
        {
            localTransforms[rootIdx] = savedRoot;
            localTransforms[midIdx] = savedMid;
            localTransforms[endIdx] = savedEnd;
        }
    }

    void AnimationEvaluator::SolveLookAtIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                           const IKChain& chain)
    {
        if (!chain.enabled || !std::isfinite(chain.weight) || chain.weight <= 0.0f || chain.boneIndices.empty())
        {
            return;
        }
        if (!IsFiniteIKVec3(chain.targetPosition))
        {
            return;
        }

        const int32_t boneIdx = chain.boneIndices[0];
        const size_t boneCount = skeleton.bones.size();
        if (boneCount == 0 || boneIdx < 0 || static_cast<size_t>(boneIdx) >= boneCount ||
            localTransforms.size() < boneCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "LookAtIK: bone index %d out of range (bones=%zu, xforms=%zu)", boneIdx, boneCount,
                           localTransforms.size());
            return;
        }
        if (HasSkeletonParentCycle(skeleton) || !IsFiniteIKMatrix(localTransforms[boneIdx]))
        {
            return;
        }

        // Step 1: Build world (global) transforms so the aim is computed in world space.
        thread_local std::vector<XMMATRIX> globalTransforms;
        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        // Step 2: Aim the bone's world forward (+Z) at the target in world space.
        XMVECTOR worldPos = globalTransforms[boneIdx].r[3];
        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR toTarget = XMVectorSubtract(target, worldPos);
        const float toTargetLenSq = XMVectorGetX(XMVector3LengthSq(toTarget));
        if (!std::isfinite(toTargetLenSq) || toTargetLenSq < kMinDirLenSq)
        {
            return; // Target coincides with the bone; nothing to aim at.
        }
        toTarget = XMVector3Normalize(toTarget);

        XMVECTOR forwardRaw = globalTransforms[boneIdx].r[2];
        const float forwardLenSq = XMVectorGetX(XMVector3LengthSq(forwardRaw));
        if (!std::isfinite(forwardLenSq) || forwardLenSq < kMinDirLenSq)
        {
            return;
        }
        XMVECTOR worldForward = XMVector3Normalize(forwardRaw);

        const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);
        bool hasRot = false;
        XMMATRIX deltaRot = BuildRotationBetweenUnitDirs(worldForward, toTarget, clampedWeight, hasRot);
        if (hasRot)
        {
            ApplyWorldDeltaRotationToBone(localTransforms, globalTransforms, skeleton, boneIdx, deltaRot);
        }
    }

} // namespace Spark::Animation
