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
#include <cstdint>
#include <new>
#include <stdexcept>

using namespace DirectX;
namespace Spark::Animation
{

    namespace
    {
        constexpr int kMaxFabrikIterations = 64;
        constexpr float kMinFabrikSegmentLength = 1.0e-6f;
        constexpr float kMinFabrikDirLenSq = 1.0e-12f;

        bool IsFiniteFabrikVec3(const XMFLOAT3& v) noexcept
        {
            return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
        }

        bool IsFiniteFabrikMatrix(const XMFLOAT4X4& mat) noexcept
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

        bool HasFabrikParentCycle(const Skeleton& skeleton) noexcept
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
        void ResolveFabrikBoneGlobal(size_t idx, const std::vector<XMFLOAT4X4>& localTransforms,
                                     const Skeleton& skeleton, std::vector<XMMATRIX>& globals,
                                     std::vector<uint8_t>& state) noexcept
        {
            const size_t boneCount = skeleton.bones.size();
            if (state[idx] == 2u)
            {
                return;
            }
            const XMMATRIX local =
                IsFiniteFabrikMatrix(localTransforms[idx]) ? XMLoadFloat4x4(&localTransforms[idx]) : XMMatrixIdentity();
            if (state[idx] == 1u)
            {
                globals[idx] = local;
                state[idx] = 2u;
                return;
            }
            state[idx] = 1u;
            const int32_t parentIdx = skeleton.bones[idx].parentIndex;
            if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount && static_cast<size_t>(parentIdx) != idx)
            {
                ResolveFabrikBoneGlobal(static_cast<size_t>(parentIdx), localTransforms, skeleton, globals, state);
                globals[idx] = local * globals[parentIdx];
            }
            else
            {
                globals[idx] = local;
            }
            state[idx] = 2u;
        }

        void RecomputeFabrikGlobals(const std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                    std::vector<XMMATRIX>& globals, std::vector<uint8_t>& state)
        {
            const size_t boneCount = skeleton.bones.size();
            globals.resize(boneCount);
            state.assign(boneCount, 0u);
            for (size_t i = 0; i < boneCount; ++i)
            {
                if (state[i] != 2u)
                {
                    ResolveFabrikBoneGlobal(i, localTransforms, skeleton, globals, state);
                }
            }
        }
    } // namespace

    void AnimationEvaluator::SolveFABRIK(std::vector<XMFLOAT4X4>& localTransforms, const Skeleton& skeleton,
                                         const IKChain& chain)
    {
        if (!chain.enabled || !std::isfinite(chain.weight) || chain.weight <= 0.0f || chain.boneIndices.size() < 2)
        {
            return;
        }
        if (!IsFiniteFabrikVec3(chain.targetPosition))
        {
            return;
        }

        const size_t boneCount = skeleton.bones.size();
        if (boneCount == 0 || localTransforms.size() < boneCount)
        {
            SPARK_LOG_WARN(Spark::LogCategory::Animation,
                           "FABRIK: localTransforms size (%zu) smaller than skeleton bone count (%zu)",
                           localTransforms.size(), boneCount);
            return;
        }

        const size_t numJoints = chain.boneIndices.size();

        // Validate every bone index against skeleton bone count and reject cyclic/duplicate joint chains.
        for (size_t i = 0; i < numJoints; ++i)
        {
            const int32_t idx = chain.boneIndices[i];
            if (idx < 0 || static_cast<size_t>(idx) >= boneCount || !IsFiniteFabrikMatrix(localTransforms[idx]))
            {
                return;
            }
            for (size_t j = i + 1; j < numJoints; ++j)
            {
                if (chain.boneIndices[j] == idx)
                {
                    return;
                }
            }
        }
        if (HasFabrikParentCycle(skeleton))
        {
            return;
        }

        const int boundedIterations = std::clamp(chain.maxIterations, 0, kMaxFabrikIterations);
        if (boundedIterations == 0)
        {
            return;
        }
        const float safeTolerance =
            (std::isfinite(chain.tolerance) && chain.tolerance > 1.0e-6f) ? chain.tolerance : 1.0e-4f;

        SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "FABRIK: solving chain with %zu joints, maxIter=%d, tol=%.4f",
                        numJoints, boundedIterations, safeTolerance);

        // Step 1: Compute global (world) transforms for all bones using reusable thread-local scratch
        thread_local std::vector<XMMATRIX> globalTransforms;
        thread_local std::vector<uint8_t> resolveState;
        RecomputeFabrikGlobals(localTransforms, skeleton, globalTransforms, resolveState);

        // Step 2: Extract world positions of each joint in the IK chain
        thread_local std::vector<XMVECTOR> positions;
        positions.resize(numJoints);
        for (size_t i = 0; i < numJoints; ++i)
        {
            const int32_t boneIdx = chain.boneIndices[i];
            positions[i] = globalTransforms[boneIdx].r[3];
        }

        // Step 3: Compute distances (bone lengths) between consecutive joints
        thread_local std::vector<float> boneLengths;
        boneLengths.resize(numJoints - 1);
        float totalLength = 0.0f;
        for (size_t i = 0; i < numJoints - 1; ++i)
        {
            XMVECTOR diff = XMVectorSubtract(positions[i + 1], positions[i]);
            const float len = XMVectorGetX(XMVector3Length(diff));
            if (!std::isfinite(len))
            {
                return;
            }
            boneLengths[i] = len;
            totalLength += len;
        }

        if (!std::isfinite(totalLength) || totalLength < kMinFabrikSegmentLength)
        {
            return;
        }

        XMVECTOR target = XMLoadFloat3(&chain.targetPosition);
        XMVECTOR rootPos = positions[0];

        // Check if the target is reachable
        XMVECTOR rootToTarget = XMVectorSubtract(target, rootPos);
        const float distToTarget = XMVectorGetX(XMVector3Length(rootToTarget));
        if (!std::isfinite(distToTarget) || distToTarget < kMinFabrikSegmentLength)
        {
            return;
        }

        if (distToTarget > totalLength)
        {
            SPARK_LOG_DEBUG(Spark::LogCategory::Animation, "FABRIK: target unreachable (dist=%.3f > reach=%.3f)",
                            distToTarget, totalLength);
            XMVECTOR dir = XMVector3Normalize(rootToTarget);
            for (size_t i = 0; i < numJoints - 1; ++i)
            {
                positions[i + 1] = XMVectorAdd(positions[i], XMVectorScale(dir, boneLengths[i]));
            }
        }
        else
        {
            // FABRIK iterative solver with deterministically bounded iteration count
            for (int iteration = 0; iteration < boundedIterations; ++iteration)
            {
                XMVECTOR endToTarget = XMVectorSubtract(target, positions[numJoints - 1]);
                const float error = XMVectorGetX(XMVector3Length(endToTarget));
                if (!std::isfinite(error) || error < safeTolerance)
                {
                    break;
                }

                // Forward pass: move end effector to target, adjust chain toward root
                positions[numJoints - 1] = target;
                for (int i = static_cast<int>(numJoints) - 2; i >= 0; --i)
                {
                    const auto segIdx = static_cast<size_t>(i);
                    if (boneLengths[segIdx] <= kMinFabrikSegmentLength)
                    {
                        positions[segIdx] = positions[segIdx + 1];
                        continue;
                    }
                    XMVECTOR diff = XMVectorSubtract(positions[segIdx], positions[segIdx + 1]);
                    const float diffLenSq = XMVectorGetX(XMVector3LengthSq(diff));
                    if (std::isfinite(diffLenSq) && diffLenSq > kMinFabrikDirLenSq)
                    {
                        XMVECTOR dir = XMVector3Normalize(diff);
                        positions[segIdx] = XMVectorAdd(positions[segIdx + 1], XMVectorScale(dir, boneLengths[segIdx]));
                    }
                    else
                    {
                        positions[segIdx] = positions[segIdx + 1];
                    }
                }

                // Backward pass: pin root, adjust chain toward end effector
                positions[0] = rootPos;
                for (size_t i = 0; i < numJoints - 1; ++i)
                {
                    if (boneLengths[i] <= kMinFabrikSegmentLength)
                    {
                        positions[i + 1] = positions[i];
                        continue;
                    }
                    XMVECTOR diff = XMVectorSubtract(positions[i + 1], positions[i]);
                    const float diffLenSq = XMVectorGetX(XMVector3LengthSq(diff));
                    if (std::isfinite(diffLenSq) && diffLenSq > kMinFabrikDirLenSq)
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

        // Step 4: Apply weight blending between original and solved positions (direct calls with weight < 1)
        const float clampedWeight = std::clamp(chain.weight, 0.0f, 1.0f);
        if (clampedWeight < 1.0f)
        {
            thread_local std::vector<XMVECTOR> origPositions;
            origPositions.resize(numJoints);
            for (size_t i = 0; i < numJoints; ++i)
            {
                const int32_t boneIdx = chain.boneIndices[i];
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
            if (boneLengths[i] <= kMinFabrikSegmentLength)
            {
                continue;
            }

            const int32_t boneIdx = chain.boneIndices[i];
            const int32_t childIdx = chain.boneIndices[i + 1];

            XMVECTOR origDiff = XMVectorSubtract(globalTransforms[childIdx].r[3], globalTransforms[boneIdx].r[3]);
            XMVECTOR newDiff = XMVectorSubtract(positions[i + 1], positions[i]);
            const float origLenSq = XMVectorGetX(XMVector3LengthSq(origDiff));
            const float newLenSq = XMVectorGetX(XMVector3LengthSq(newDiff));
            if (!std::isfinite(origLenSq) || !std::isfinite(newLenSq) || origLenSq < kMinFabrikDirLenSq ||
                newLenSq < kMinFabrikDirLenSq)
            {
                continue;
            }

            XMVECTOR origDir = XMVector3Normalize(origDiff);
            XMVECTOR newDir = XMVector3Normalize(newDiff);

            XMVECTOR rotAxis = XMVector3Cross(origDir, newDir);
            const float rawDot = XMVectorGetX(XMVector3Dot(origDir, newDir));
            if (!std::isfinite(rawDot))
            {
                continue;
            }
            const float dotProduct = std::clamp(rawDot, -1.0f, 1.0f);
            const float axisLenSq = XMVectorGetX(XMVector3LengthSq(rotAxis));

            bool hasRotation = false;
            XMMATRIX worldDelta = XMMatrixIdentity();
            if (std::isfinite(axisLenSq) && axisLenSq > 1e-10f)
            {
                const float angle = std::acos(dotProduct);
                if (std::isfinite(angle) && std::fabs(angle) > 1e-7f)
                {
                    worldDelta = XMMatrixRotationAxis(XMVector3Normalize(rotAxis), angle);
                    hasRotation = true;
                }
            }
            else if (dotProduct < -0.9999f)
            {
                XMVECTOR perp = XMVector3Cross(origDir, XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f));
                if (!(XMVectorGetX(XMVector3LengthSq(perp)) >= 1e-6f))
                {
                    perp = XMVector3Cross(origDir, XMVectorSet(1.0f, 0.0f, 0.0f, 0.0f));
                }
                if (XMVectorGetX(XMVector3LengthSq(perp)) >= 1e-6f)
                {
                    worldDelta = XMMatrixRotationAxis(XMVector3Normalize(perp), XM_PI);
                    hasRotation = true;
                }
            }

            if (hasRotation)
            {
                XMMATRIX local = XMLoadFloat4x4(&localTransforms[boneIdx]);
                XMVECTOR localPos = local.r[3];
                XMMATRIX localLinear = local;
                localLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);

                const int32_t parentIdx = skeleton.bones[boneIdx].parentIndex;
                XMMATRIX rotatedLocal;
                if (parentIdx >= 0 && static_cast<size_t>(parentIdx) < boneCount)
                {
                    XMMATRIX parentLinear = globalTransforms[parentIdx];
                    parentLinear.r[3] = XMVectorSet(0.0f, 0.0f, 0.0f, 1.0f);
                    XMVECTOR det{};
                    XMMATRIX parentLinearInv = XMMatrixInverse(&det, parentLinear);
                    if (!std::isfinite(XMVectorGetX(det)) || std::fabs(XMVectorGetX(det)) < 1e-10f)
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
                XMFLOAT4X4 stored{};
                XMStoreFloat4x4(&stored, rotatedLocal);
                if (IsFiniteFabrikMatrix(stored))
                {
                    localTransforms[boneIdx] = stored;
                    // Re-propagate downstream bone global transforms for the next joint in the chain
                    RecomputeFabrikGlobals(localTransforms, skeleton, globalTransforms, resolveState);
                }
            }
        }
    }

} // namespace Spark::Animation
