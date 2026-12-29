/**
 * @file InverseKinematicsFABRIK.cpp
 * @brief IK solver implementation — FABRIK
 *
 * Extracted from InverseKinematics.cpp to keep each file focused on a single responsibility.
 */
#include "../../Core/Platform.h"
#include "AnimationSystem.h"
#include "../../Utils/LogMacros.h"
#include <algorithm>
#include <cmath>

using namespace DirectX;
namespace Spark::Animation
{

    void AnimationEvaluator::SolveFABRIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                         const IKChain& chain)
    {
        if (!chain.enabled || chain.weight <= 0.0f || chain.boneIndices.size() < 2)
            return;

        const size_t boneCount = skeleton.bones.size();
        if (boneCount == 0 || localTransforms.size() < boneCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "FABRIK: localTransforms size (%zu) smaller than skeleton bone count (%zu)",
                           localTransforms.size(), boneCount);
            return;
        }

        SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "FABRIK: solving chain with %zu joints, maxIter=%d, tol=%.4f",
                        chain.boneIndices.size(), chain.maxIterations, chain.tolerance);

        const size_t numJoints = chain.boneIndices.size();

        // Validate every bone index against skeleton bone count (S4-HIGH-10)
        for (size_t i = 0; i < numJoints; ++i)
        {
            int32_t idx = chain.boneIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= boneCount)
                return;
        }

        auto recomputeGlobals = [&](std::vector<XMMATRIX>& globals)
        {
            globals.resize(boneCount);
            for (size_t i = 0; i < boneCount; ++i)
            {
                XMMATRIX local = XMLoadFloat4x4(&localTransforms[i]);
                int32_t parentIdx = skeleton.bones[i].parentIndex;
                if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
                {
                    globals[i] = local * globals[parentIdx];
                }
                else
                {
                    globals[i] = local;
                }
            }
        };

        // Step 1: Compute global (world) transforms for all bones in the skeleton
        std::vector<XMMATRIX> globalTransforms;
        recomputeGlobals(globalTransforms);

        // Step 2: Extract world positions of each joint in the IK chain
        std::vector<XMVECTOR> positions(numJoints);
        for (size_t i = 0; i < numJoints; ++i)
        {
            int32_t boneIdx = chain.boneIndices[i];
            positions[i] = globalTransforms[boneIdx].r[3];
        }

        // Step 3: Compute distances (bone lengths) between consecutive joints
        std::vector<float> boneLengths(numJoints - 1);
        float totalLength = 0.0f;
        for (size_t i = 0; i < numJoints - 1; ++i)
        {
            XMVECTOR diff = XMVectorSubtract(positions[i + 1], positions[i]);
            boneLengths[i] = XMVectorGetX(XMVector3Length(diff));
            totalLength += boneLengths[i];
        }

        if (totalLength < 1e-6f)
            return;

        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR rootPos = positions[0];

        // Check if the target is reachable
        XMVECTOR rootToTarget = XMVectorSubtract(target, rootPos);
        float distToTarget = XMVectorGetX(XMVector3Length(rootToTarget));

        if (distToTarget > totalLength)
        {
            if (distToTarget < 1e-6f)
                return;
            SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "FABRIK: target unreachable (dist=%.3f > reach=%.3f)",
                            distToTarget, totalLength);
            XMVECTOR dir = XMVector3Normalize(rootToTarget);
            for (size_t i = 0; i < numJoints - 1; ++i)
            {
                positions[i + 1] = XMVectorAdd(positions[i], XMVectorScale(dir, boneLengths[i]));
            }
        }
        else if (distToTarget >= 1e-6f)
        {
            // FABRIK iterative solver
            for (int iteration = 0; iteration < chain.maxIterations; ++iteration)
            {
                XMVECTOR endToTarget = XMVectorSubtract(target, positions[numJoints - 1]);
                float error = XMVectorGetX(XMVector3Length(endToTarget));
                if (error < chain.tolerance)
                    break;

                // Forward pass: move end effector to target, adjust chain toward root
                positions[numJoints - 1] = target;
                for (int i = static_cast<int>(numJoints) - 2; i >= 0; --i)
                {
                    XMVECTOR diff = XMVectorSubtract(positions[i], positions[i + 1]);
                    if (XMVectorGetX(XMVector3LengthSq(diff)) > 1e-12f)
                    {
                        XMVECTOR dir = XMVector3Normalize(diff);
                        positions[i] = XMVectorAdd(positions[i + 1], XMVectorScale(dir, boneLengths[i]));
                    }
                    else
                    {
                        positions[i] = positions[i + 1];
                    }
                }

                // Backward pass: pin root, adjust chain toward end effector
                positions[0] = rootPos;
                for (size_t i = 0; i < numJoints - 1; ++i)
                {
                    XMVECTOR diff = XMVectorSubtract(positions[i + 1], positions[i]);
                    if (XMVectorGetX(XMVector3LengthSq(diff)) > 1e-12f)
                    {
                        XMVECTOR dir = XMVector3Normalize(diff);
                        positions[i + 1] = XMVectorAdd(positions[i], XMVectorScale(dir, boneLengths[i]));
                    }
                    else
                    {
                        positions[i + 1] = positions[i];
                    }
                }
            }
        }
        else
        {
            // Target coincides with root position — avoid zero-length normalize NaNs
            return;
        }

        // Step 4: Apply weight blending between original and solved positions (direct calls with weight < 1)
        const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);
        if (clampedWeight < 1.0f)
        {
            std::vector<XMVECTOR> origPositions(numJoints);
            for (size_t i = 0; i < numJoints; ++i)
            {
                int32_t boneIdx = chain.boneIndices[i];
                origPositions[i] = globalTransforms[boneIdx].r[3];
            }
            for (size_t i = 0; i < numJoints; ++i)
            {
                positions[i] = XMVectorLerp(origPositions[i], positions[i], clampedWeight);
            }
        }

        // Step 5: Update bone local transforms from the solved world positions.
        // Transform each world-space delta rotation into parent-bone local space and
        // re-propagate downstream global transforms so subsequent joints solve cleanly.
        for (size_t i = 0; i < numJoints - 1; ++i)
        {
            int32_t boneIdx = chain.boneIndices[i];
            int32_t childIdx = chain.boneIndices[i + 1];

            XMVECTOR origDiff = XMVectorSubtract(globalTransforms[childIdx].r[3], globalTransforms[boneIdx].r[3]);
            XMVECTOR newDiff = XMVectorSubtract(positions[i + 1], positions[i]);
            if (XMVectorGetX(XMVector3LengthSq(origDiff)) < 1e-12f || XMVectorGetX(XMVector3LengthSq(newDiff)) < 1e-12f)
            {
                continue;
            }

            XMVECTOR origDir = XMVector3Normalize(origDiff);
            XMVECTOR newDir = XMVector3Normalize(newDiff);

            XMVECTOR rotAxis = XMVector3Cross(origDir, newDir);
            float dotProduct = std::clamp(XMVectorGetX(XMVector3Dot(origDir, newDir)), -1.0f, 1.0f);

            bool hasRotation = false;
            XMMATRIX worldDelta = XMMatrixIdentity();
            if (XMVectorGetX(XMVector3LengthSq(rotAxis)) > 1e-10f)
            {
                float angle = std::acos(dotProduct);
                if (std::fabs(angle) > 1e-7f)
                {
                    worldDelta = XMMatrixRotationAxis(XMVector3Normalize(rotAxis), angle);
                    hasRotation = true;
                }
            }
            else if (dotProduct < -0.9999f)
            {
                XMVECTOR perp = XMVector3Cross(origDir, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
                if (XMVectorGetX(XMVector3LengthSq(perp)) < 1e-6f)
                {
                    perp = XMVector3Cross(origDir, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
                }
                worldDelta = XMMatrixRotationAxis(XMVector3Normalize(perp), XM_PI);
                hasRotation = true;
            }

            if (hasRotation)
            {
                XMMATRIX local = XMLoadFloat4x4(&localTransforms[boneIdx]);
                XMVECTOR localPos = local.r[3];
                XMMATRIX localLinear = local;
                localLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);

                int32_t parentIdx = skeleton.bones[boneIdx].parentIndex;
                XMMATRIX rotatedLocal;
                if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
                {
                    XMMATRIX parentLinear = globalTransforms[parentIdx];
                    parentLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                    XMVECTOR det{};
                    XMMATRIX parentLinearInv = XMMatrixInverse(&det, parentLinear);
                    if (std::fabs(XMVectorGetX(det)) < 1e-10f)
                    {
                        continue;
                    }
                    // Row-vector convention: newLocal = local * parentRot * worldDelta * inv(parentRot)
                    rotatedLocal = localLinear * parentLinear * worldDelta * parentLinearInv;
                }
                else
                {
                    rotatedLocal = localLinear * worldDelta;
                }

                rotatedLocal.r[3] = localPos;
                XMStoreFloat4x4(&localTransforms[boneIdx], rotatedLocal);

                // Re-propagate downstream bone global transforms for the next joint in the chain
                recomputeGlobals(globalTransforms);
            }
        }
    }

} // namespace Spark::Animation
