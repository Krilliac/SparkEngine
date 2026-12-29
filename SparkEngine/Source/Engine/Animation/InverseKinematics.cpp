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

using namespace DirectX;
namespace Spark::Animation
{
    namespace
    {
        void ComputeGlobalTransforms(const Skeleton& skeleton, const std::vector<XMFLOAT4X4>& localTransforms,
                                     std::vector<XMMATRIX>& globalTransforms)
        {
            const size_t boneCount = skeleton.bones.size();
            globalTransforms.resize(boneCount);
            for (size_t i = 0; i < boneCount; ++i)
            {
                XMMATRIX local = XMLoadFloat4x4(&localTransforms[i]);
                int32_t parentIdx = skeleton.bones[i].parentIndex;
                if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
                {
                    globalTransforms[i] = local * globalTransforms[parentIdx];
                }
                else
                {
                    globalTransforms[i] = local;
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
                if (std::fabs(XMVectorGetX(det)) < 1e-10f)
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
            XMStoreFloat4x4(&localTransforms[boneIdx], newLocal);
        }

        XMMATRIX BuildRotationBetweenUnitDirs(XMVECTOR fromUnit, XMVECTOR toUnit, float weightScale, bool& hasRotation)
        {
            hasRotation = false;
            float dot = std::clamp(XMVectorGetX(XMVector3Dot(fromUnit, toUnit)), -1.0f, 1.0f);
            XMVECTOR axis = XMVector3Cross(fromUnit, toUnit);
            float axisLenSq = XMVectorGetX(XMVector3LengthSq(axis));

            if (axisLenSq > 1e-10f)
            {
                float angle = std::acos(dot) * weightScale;
                if (std::fabs(angle) > 1e-7f)
                {
                    hasRotation = true;
                    return XMMatrixRotationAxis(XMVector3Normalize(axis), angle);
                }
                return XMMatrixIdentity();
            }

            if (dot < -0.9999f)
            {
                // 180-degree opposite directions: pick an arbitrary perpendicular axis
                XMVECTOR perp = XMVector3Cross(fromUnit, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
                if (XMVectorGetX(XMVector3LengthSq(perp)) < 1e-6f)
                {
                    perp = XMVector3Cross(fromUnit, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
                }
                hasRotation = true;
                return XMMatrixRotationAxis(XMVector3Normalize(perp), XM_PI * weightScale);
            }

            return XMMatrixIdentity();
        }
    } // namespace

    void AnimationEvaluator::SolveTwoBoneIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                            const IKChain& chain)
    {
        if (!chain.enabled || chain.weight <= 0.0f || chain.boneIndices.size() < 3)
            return;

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

        const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);
        std::vector<XMFLOAT4X4> preIK;
        if (clampedWeight < 1.0f)
        {
            preIK = localTransforms;
        }

        // Step 1: Compute world (global) transforms for all bones
        std::vector<XMMATRIX> globalTransforms;
        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        XMVECTOR rootPos = globalTransforms[rootIdx].r[3];
        XMVECTOR midPos = globalTransforms[midIdx].r[3];
        XMVECTOR endPos = globalTransforms[endIdx].r[3];
        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR poleVec = XMLoadFloat3(&chain.poleVector);

        float upperLen = XMVectorGetX(XMVector3Length(XMVectorSubtract(midPos, rootPos)));
        float lowerLen = XMVectorGetX(XMVector3Length(XMVectorSubtract(endPos, midPos)));

        if (upperLen < 1e-6f || lowerLen < 1e-6f)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation, "TwoBoneIK: degenerate bone lengths (upper=%.6f lower=%.6f)",
                           upperLen, lowerLen);
            return;
        }

        XMVECTOR rootToTarget = XMVectorSubtract(target, rootPos);
        float targetDist = XMVectorGetX(XMVector3Length(rootToTarget));
        if (targetDist < 1e-6f)
            return;

        float beforeError = XMVectorGetX(XMVector3Length(XMVectorSubtract(endPos, target)));

        // Clamp target distance to reachable range so the cosine law stays valid
        float maxReach = upperLen + lowerLen - 1e-4f;
        float minReach = std::fabs(upperLen - lowerLen) + 1e-4f;
        if (minReach > maxReach)
            minReach = maxReach;
        float clampedDist = std::clamp(targetDist, minReach, maxReach);

        // Step 2: Cosine law for angle at root
        float cosAngleRoot =
            (upperLen * upperLen + clampedDist * clampedDist - lowerLen * lowerLen) / (2.0f * upperLen * clampedDist);
        cosAngleRoot = std::clamp(cosAngleRoot, -1.0f, 1.0f);
        float angleAtRoot = std::acos(cosAngleRoot);

        // Step 3: IK plane from pole vector
        XMVECTOR targetDir = XMVector3Normalize(rootToTarget);

        XMVECTOR poleDir = XMVectorSubtract(poleVec, rootPos);
        float poleDot = XMVectorGetX(XMVector3Dot(poleDir, targetDir));
        XMVECTOR poleOnPlane = XMVectorSubtract(poleDir, XMVectorScale(targetDir, poleDot));
        float poleOnPlaneLen = XMVectorGetX(XMVector3Length(poleOnPlane));

        XMVECTOR bendAxis;
        if (poleOnPlaneLen > 1e-6f)
        {
            bendAxis = XMVector3Normalize(poleOnPlane);
        }
        else
        {
            XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
            bendAxis = XMVector3Cross(targetDir, up);
            if (XMVectorGetX(XMVector3LengthSq(bendAxis)) < 1e-6f)
            {
                up = XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f);
                bendAxis = XMVector3Cross(targetDir, up);
            }
            bendAxis = XMVector3Normalize(bendAxis);
        }

        XMVECTOR planeNormalRaw = XMVector3Cross(targetDir, bendAxis);
        if (XMVectorGetX(XMVector3LengthSq(planeNormalRaw)) < 1e-12f)
            return;
        XMVECTOR ikPlaneNormal = XMVector3Normalize(planeNormalRaw);

        // Step 4: Desired mid-joint world position
        XMMATRIX rootRot = XMMatrixRotationAxis(ikPlaneNormal, angleAtRoot);
        XMVECTOR upperDirRaw = XMVector3TransformNormal(targetDir, rootRot);
        if (XMVectorGetX(XMVector3LengthSq(upperDirRaw)) < 1e-12f)
            return;
        XMVECTOR upperDir = XMVector3Normalize(upperDirRaw);
        XMVECTOR desiredMidPos = XMVectorAdd(rootPos, XMVectorScale(upperDir, upperLen));

        // Step 5: Rotate root bone in parent-bone local space
        XMVECTOR currentRootToMidRaw = XMVectorSubtract(midPos, rootPos);
        XMVECTOR desiredRootToMidRaw = XMVectorSubtract(desiredMidPos, rootPos);
        if (XMVectorGetX(XMVector3LengthSq(currentRootToMidRaw)) > 1e-12f &&
            XMVectorGetX(XMVector3LengthSq(desiredRootToMidRaw)) > 1e-12f)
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

        if (XMVectorGetX(XMVector3LengthSq(currentMidToEndRaw)) > 1e-12f &&
            XMVectorGetX(XMVector3LengthSq(desiredMidToEndRaw)) > 1e-12f)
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

        float afterError = XMVectorGetX(XMVector3Length(XMVectorSubtract(globalTransforms[endIdx].r[3], target)));
        if (afterError >= beforeError)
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
                    if (std::fabs(XMVectorGetX(det)) >= 1e-10f)
                    {
                        localPosition = XMVector3TransformCoord(worldPosition, parentInv);
                    }
                }
                local.r[3] = XMVectorSet(XMVectorGetX(localPosition), XMVectorGetY(localPosition),
                                         XMVectorGetZ(localPosition), 1.0f);
                XMStoreFloat4x4(&localTransforms[boneIdx], local);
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
            for (int32_t boneIdx : {rootIdx, midIdx, endIdx})
            {
                XMMATRIX mPre = XMLoadFloat4x4(&preIK[boneIdx]);
                XMMATRIX mPost = XMLoadFloat4x4(&localTransforms[boneIdx]);
                XMVECTOR sPre, rPre, tPre, sPost, rPost, tPost;
                XMMatrixDecompose(&sPre, &rPre, &tPre, mPre);
                XMMatrixDecompose(&sPost, &rPost, &tPost, mPost);

                XMVECTOR s = XMVectorLerp(sPre, sPost, clampedWeight);
                XMVECTOR r = XMQuaternionNormalize(XMQuaternionSlerp(rPre, rPost, clampedWeight));
                XMVECTOR t = XMVectorLerp(tPre, tPost, clampedWeight);
                XMStoreFloat4x4(&localTransforms[boneIdx], XMMatrixScalingFromVector(s) *
                                                               XMMatrixRotationQuaternion(r) *
                                                               XMMatrixTranslationFromVector(t));
            }
        }
    }

    void AnimationEvaluator::SolveLookAtIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                           const IKChain& chain)
    {
        if (!chain.enabled || chain.weight <= 0.0f || chain.boneIndices.empty())
            return;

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

        // Step 1: Build world (global) transforms so the aim is computed in world space.
        std::vector<XMMATRIX> globalTransforms;
        ComputeGlobalTransforms(skeleton, localTransforms, globalTransforms);

        // Step 2: Aim the bone's world forward (+Z) at the target in world space.
        XMVECTOR worldPos = globalTransforms[boneIdx].r[3];
        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR toTarget = XMVectorSubtract(target, worldPos);
        if (XMVectorGetX(XMVector3LengthSq(toTarget)) < 1e-12f)
            return; // Target coincides with the bone; nothing to aim at.
        toTarget = XMVector3Normalize(toTarget);

        XMVECTOR forwardRaw = globalTransforms[boneIdx].r[2];
        if (XMVectorGetX(XMVector3LengthSq(forwardRaw)) < 1e-12f)
            return;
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
