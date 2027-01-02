/**
 * @file FrustumCulling.h
 * @brief Camera frustum extraction and AABB/sphere visibility testing
 * @author Spark Engine Team
 * @date 2025
 *
 * Provides a Frustum class that extracts the six clip planes from a
 * view-projection matrix, and tests axis-aligned bounding boxes (AABBs)
 * and bounding spheres against them. Used by the RenderSystem to skip
 * draw calls for objects that are entirely outside the camera's view.
 *
 * ## Usage
 * @code
 *   Frustum frustum;
 *   frustum.ExtractPlanes(viewProj);
 *
 *   AABB box = { {-1,-1,-1}, {1,1,1} };
 *   if (frustum.TestAABB(box)) {
 *       // Object is potentially visible — submit draw call
 *   }
 * @endcode
 *
 * ## Integration with ECS
 * The RenderSystem calls `Frustum::ExtractPlanes()` once per frame, then
 * tests each MeshRenderer's bounding volume before submitting geometry.
 *
 * @see RenderSystem, MeshRenderer, Camera
 */

#pragma once
#include "../Core/Platform.h"

#ifdef SPARK_PLATFORM_WINDOWS
#include "Core/Platform.h"
#include <array>
#include <atomic>
#include <cmath>
#include <vector>

#include "../Utils/JobSystem.h"

namespace Spark::Graphics
{

    /**
 * @brief Axis-aligned bounding box represented by min/max corners.
 */
    struct AABB
    {
        DirectX::XMFLOAT3 min{0, 0, 0};
        DirectX::XMFLOAT3 max{0, 0, 0};

        /** @brief Compute the center point of the AABB. */
        DirectX::XMFLOAT3 Center() const
        {
            return {(min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f, (min.z + max.z) * 0.5f};
        }

        /** @brief Compute the half-extents (half-size) of the AABB. */
        DirectX::XMFLOAT3 Extents() const
        {
            return {(max.x - min.x) * 0.5f, (max.y - min.y) * 0.5f, (max.z - min.z) * 0.5f};
        }
    };

    /**
 * @brief Bounding sphere for frustum culling (center/radius).
 *
 * Named CullingSphere to avoid conflict with Physics/CollisionSystem.h
 * BoundingSphere which uses different member names (Center/Radius).
 */
    struct CullingSphere
    {
        DirectX::XMFLOAT3 center{0, 0, 0};
        float radius = 0.0f;
    };

    /**
 * @brief A single plane in Hessian normal form (ax + by + cz + d = 0).
 */
    struct Plane
    {
        float a = 0, b = 0, c = 0, d = 0;

        /** @brief Normalize the plane equation so (a,b,c) is a unit vector. */
        void Normalize()
        {
            float len = std::sqrt(a * a + b * b + c * c);
            if (len > 0.0f)
            {
                float inv = 1.0f / len;
                a *= inv;
                b *= inv;
                c *= inv;
                d *= inv;
            }
        }

        /** @brief Signed distance from a point to the plane. Positive = front side. */
        float DistanceToPoint(const DirectX::XMFLOAT3& p) const { return a * p.x + b * p.y + c * p.z + d; }
    };

    /**
 * @brief Visibility test result from frustum queries.
 */
    enum class CullResult
    {
        Outside,     ///< Entirely outside the frustum — safe to skip
        Inside,      ///< Entirely inside the frustum
        Intersecting ///< Partially inside — must be rendered
    };

    /**
 * @brief Camera frustum defined by six clip planes, extracted from a VP matrix.
 *
 * The Griggs-Hartmann method extracts planes directly from the combined
 * view-projection matrix, avoiding the need for inverse transforms. Each
 * plane normal points **inward** (toward the visible region).
 */
    class Frustum
    {
      public:
        /** @brief Plane indices for readability. */
        enum class PlaneIndex : int
        {
            Left = 0,
            Right,
            Bottom,
            Top,
            Near,
            Far,
            Count
        };

        static constexpr int kPlaneCount = static_cast<int>(PlaneIndex::Count);

        /**
     * @brief Extract the six frustum planes from a view-projection matrix.
     *
     * Call once per frame (or whenever the camera changes). The planes are
     * normalized so that distance queries return correct world-space values.
     *
     * @param viewProj  Combined View × Projection matrix (row-major).
     */
        void ExtractPlanes(const DirectX::XMMATRIX& viewProj)
        {
            using enum PlaneIndex;
            DirectX::XMFLOAT4X4 m;
            DirectX::XMStoreFloat4x4(&m, viewProj);

            // Left: row3 + row0
            m_planes[static_cast<int>(Left)] = {m._14 + m._11, m._24 + m._21, m._34 + m._31, m._44 + m._41};
            // Right: row3 - row0
            m_planes[static_cast<int>(Right)] = {m._14 - m._11, m._24 - m._21, m._34 - m._31, m._44 - m._41};
            // Bottom: row3 + row1
            m_planes[static_cast<int>(Bottom)] = {m._14 + m._12, m._24 + m._22, m._34 + m._32, m._44 + m._42};
            // Top: row3 - row1
            m_planes[static_cast<int>(Top)] = {m._14 - m._12, m._24 - m._22, m._34 - m._32, m._44 - m._42};
            // Near: row2 (DirectX convention: 0 <= z <= w)
            m_planes[static_cast<int>(Near)] = {m._13, m._23, m._33, m._43};
            // Far: row3 - row2
            m_planes[static_cast<int>(Far)] = {m._14 - m._13, m._24 - m._23, m._34 - m._33, m._44 - m._43};

            for (auto& plane : m_planes)
            {
                plane.Normalize();
            }
        }

        /**
     * @brief Test an AABB against the frustum.
     *
     * Uses the "positive vertex" optimisation: for each plane, test only the
     * AABB corner that is most in the direction of the plane normal.
     *
     * @param box  The axis-aligned bounding box to test.
     * @return CullResult indicating visibility.
     */
        CullResult TestAABB(const AABB& box) const
        {
            bool allInside = true;

            for (int i = 0; i < kPlaneCount; ++i)
            {
                const Plane& p = m_planes[i];

                // Positive vertex: the corner furthest along the plane normal
                DirectX::XMFLOAT3 pVertex{(p.a >= 0) ? box.max.x : box.min.x, (p.b >= 0) ? box.max.y : box.min.y,
                                          (p.c >= 0) ? box.max.z : box.min.z};

                // Negative vertex: the corner closest along the plane normal
                DirectX::XMFLOAT3 nVertex{(p.a >= 0) ? box.min.x : box.max.x, (p.b >= 0) ? box.min.y : box.max.y,
                                          (p.c >= 0) ? box.min.z : box.max.z};

                // If positive vertex is outside, the whole box is outside
                if (p.DistanceToPoint(pVertex) < 0.0f)
                {
                    return CullResult::Outside;
                }

                // If negative vertex is outside, the box intersects this plane
                if (p.DistanceToPoint(nVertex) < 0.0f)
                {
                    allInside = false;
                }
            }

            return allInside ? CullResult::Inside : CullResult::Intersecting;
        }

        /**
     * @brief Quick boolean test — returns true if the AABB is at least partially visible.
     */
        bool IsVisible(const AABB& box) const { return TestAABB(box) != CullResult::Outside; }

        /**
     * @brief Test a bounding sphere against the frustum.
     *
     * @param sphere  The bounding sphere to test.
     * @return CullResult indicating visibility.
     */
        CullResult TestSphere(const CullingSphere& sphere) const
        {
            bool allInside = true;

            for (int i = 0; i < kPlaneCount; ++i)
            {
                float dist = m_planes[i].DistanceToPoint(sphere.center);

                if (dist < -sphere.radius)
                {
                    return CullResult::Outside;
                }
                if (dist < sphere.radius)
                {
                    allInside = false;
                }
            }

            return allInside ? CullResult::Inside : CullResult::Intersecting;
        }

        /**
     * @brief Quick boolean test — returns true if the sphere is at least partially visible.
     */
        bool IsVisible(const CullingSphere& sphere) const { return TestSphere(sphere) != CullResult::Outside; }

        /**
     * @brief Test a single point against the frustum.
     */
        bool IsPointInside(const DirectX::XMFLOAT3& point) const
        {
            for (int i = 0; i < kPlaneCount; ++i)
            {
                if (m_planes[i].DistanceToPoint(point) < 0.0f)
                {
                    return false;
                }
            }
            return true;
        }

        /** @brief Access a frustum plane by index (clamped to valid range [0, 5]). */
        const Plane& GetPlane(int index) const
        {
            const int clamped = (index < 0) ? 0 : ((index >= kPlaneCount) ? (kPlaneCount - 1) : index);
            return m_planes[clamped];
        }

        /**
         * @brief Batch-cull multiple AABBs using SIMD (Redot/ReX-inspired optimization).
         *
         * Tests N AABBs against the frustum in a single call. Uses SSE SIMD to
         * process 4 plane-distance tests per instruction. Writes a boolean result
         * per AABB into the output array.
         *
         * @param boxes       Array of AABBs to test.
         * @param count       Number of AABBs.
         * @param outVisible  Output array (must have `count` entries). True = visible.
         * @return Number of visible AABBs.
         */
        uint32_t BatchTestAABB(const AABB* boxes, uint32_t count, bool* outVisible) const
        {
            if (count == 0 || !boxes || !outVisible)
            {
                return 0;
            }

            uint32_t visibleCount = 0;

            // Pre-load all 6 plane normals and distances into two 4-wide SIMD groups:
            // Group 0: Left, Right, Bottom, Top (planes 0..3)
            // Group 1: Near, Far, Near, Far (planes 4..5 duplicated across lanes)
            const DirectX::XMVECTOR zero = DirectX::XMVectorZero();
            const DirectX::XMVECTOR planeNormX0 =
                DirectX::XMVectorSet(m_planes[0].a, m_planes[1].a, m_planes[2].a, m_planes[3].a);
            const DirectX::XMVECTOR planeNormY0 =
                DirectX::XMVectorSet(m_planes[0].b, m_planes[1].b, m_planes[2].b, m_planes[3].b);
            const DirectX::XMVECTOR planeNormZ0 =
                DirectX::XMVectorSet(m_planes[0].c, m_planes[1].c, m_planes[2].c, m_planes[3].c);
            const DirectX::XMVECTOR planeDist0 =
                DirectX::XMVectorSet(m_planes[0].d, m_planes[1].d, m_planes[2].d, m_planes[3].d);
            const DirectX::XMVECTOR signMaskX0 = DirectX::XMVectorGreaterOrEqual(planeNormX0, zero);
            const DirectX::XMVECTOR signMaskY0 = DirectX::XMVectorGreaterOrEqual(planeNormY0, zero);
            const DirectX::XMVECTOR signMaskZ0 = DirectX::XMVectorGreaterOrEqual(planeNormZ0, zero);

            const DirectX::XMVECTOR planeNormX1 =
                DirectX::XMVectorSet(m_planes[4].a, m_planes[5].a, m_planes[4].a, m_planes[5].a);
            const DirectX::XMVECTOR planeNormY1 =
                DirectX::XMVectorSet(m_planes[4].b, m_planes[5].b, m_planes[4].b, m_planes[5].b);
            const DirectX::XMVECTOR planeNormZ1 =
                DirectX::XMVectorSet(m_planes[4].c, m_planes[5].c, m_planes[4].c, m_planes[5].c);
            const DirectX::XMVECTOR planeDist1 =
                DirectX::XMVectorSet(m_planes[4].d, m_planes[5].d, m_planes[4].d, m_planes[5].d);
            const DirectX::XMVECTOR signMaskX1 = DirectX::XMVectorGreaterOrEqual(planeNormX1, zero);
            const DirectX::XMVECTOR signMaskY1 = DirectX::XMVectorGreaterOrEqual(planeNormY1, zero);
            const DirectX::XMVECTOR signMaskZ1 = DirectX::XMVectorGreaterOrEqual(planeNormZ1, zero);

            for (uint32_t i = 0; i < count; ++i)
            {
                const AABB& box = boxes[i];
                // Reject inverted or NaN AABBs cleanly
                if (!(box.min.x <= box.max.x && box.min.y <= box.max.y && box.min.z <= box.max.z))
                {
                    outVisible[i] = false;
                    continue;
                }

                const DirectX::XMVECTOR minX = DirectX::XMVectorReplicate(box.min.x);
                const DirectX::XMVECTOR maxX = DirectX::XMVectorReplicate(box.max.x);
                const DirectX::XMVECTOR minY = DirectX::XMVectorReplicate(box.min.y);
                const DirectX::XMVECTOR maxY = DirectX::XMVectorReplicate(box.max.y);
                const DirectX::XMVECTOR minZ = DirectX::XMVectorReplicate(box.min.z);
                const DirectX::XMVECTOR maxZ = DirectX::XMVectorReplicate(box.max.z);

                // Test planes 0..3 using SIMD: ALL 4 signed distances must be >= 0.
                // (XMVector4Less previously tested whether ALL 4 were < 0 simultaneously,
                // which falsely reported off-frustum AABBs as visible.)
                const DirectX::XMVECTOR pX0 = DirectX::XMVectorSelect(minX, maxX, signMaskX0);
                const DirectX::XMVECTOR pY0 = DirectX::XMVectorSelect(minY, maxY, signMaskY0);
                const DirectX::XMVECTOR pZ0 = DirectX::XMVectorSelect(minZ, maxZ, signMaskZ0);
                const DirectX::XMVECTOR dist0 =
                    DirectX::XMVectorAdd(DirectX::XMVectorAdd(DirectX::XMVectorMultiply(planeNormX0, pX0),
                                                              DirectX::XMVectorMultiply(planeNormY0, pY0)),
                                         DirectX::XMVectorAdd(DirectX::XMVectorMultiply(planeNormZ0, pZ0), planeDist0));

                bool visible = false;
                if (DirectX::XMVector4GreaterOrEqual(dist0, zero))
                {
                    const DirectX::XMVECTOR pX1 = DirectX::XMVectorSelect(minX, maxX, signMaskX1);
                    const DirectX::XMVECTOR pY1 = DirectX::XMVectorSelect(minY, maxY, signMaskY1);
                    const DirectX::XMVECTOR pZ1 = DirectX::XMVectorSelect(minZ, maxZ, signMaskZ1);
                    const DirectX::XMVECTOR dist1 = DirectX::XMVectorAdd(
                        DirectX::XMVectorAdd(DirectX::XMVectorMultiply(planeNormX1, pX1),
                                             DirectX::XMVectorMultiply(planeNormY1, pY1)),
                        DirectX::XMVectorAdd(DirectX::XMVectorMultiply(planeNormZ1, pZ1), planeDist1));
                    visible = DirectX::XMVector4GreaterOrEqual(dist1, zero);
                }

                outVisible[i] = visible;
                if (visible)
                    ++visibleCount;
            }

            return visibleCount;
        }

        /**
         * @brief Parallel batch-cull AABBs across worker threads (Ogre-Next-inspired).
         *
         * Splits the AABB array into chunks and dispatches each to the JobSystem.
         * Each worker runs BatchTestAABB on its slice. Blocks until all workers finish.
         * Falls back to single-threaded BatchTestAABB if the JobSystem is not initialized
         * or the count is below minBatchSize.
         *
         * @param boxes       Array of AABBs to test.
         * @param count       Number of AABBs.
         * @param outVisible  Output array (must have `count` entries). True = visible.
         * @param minBatchSize Minimum items per worker (default 256).
         * @return Number of visible AABBs.
         */
        uint32_t ParallelBatchCull(const AABB* boxes, uint32_t count, bool* outVisible,
                                   uint32_t minBatchSize = 256) const
        {
            if (count == 0 || !boxes || !outVisible)
            {
                return 0;
            }

            const uint32_t effectiveBatch = (minBatchSize > 0) ? minBatchSize : 1u;
            auto& jobs = Spark::JobSystem::Get();

            // Fall back to single-threaded if JobSystem unavailable or small count
            if (!jobs.IsInitialized() || count <= effectiveBatch)
            {
                return BatchTestAABB(boxes, count, outVisible);
            }

            std::atomic<uint32_t> totalVisible{0};
            const uint32_t chunkCount = (count + effectiveBatch - 1u) / effectiveBatch;

            jobs.ParallelFor(
                0, static_cast<int>(chunkCount),
                [&](int chunkIndex)
                {
                    const uint32_t start = static_cast<uint32_t>(chunkIndex) * effectiveBatch;
                    const uint32_t sliceCount = ((count - start) < effectiveBatch) ? (count - start) : effectiveBatch;
                    const uint32_t sliceVisible = BatchTestAABB(boxes + start, sliceCount, outVisible + start);
                    if (sliceVisible > 0)
                    {
                        totalVisible.fetch_add(sliceVisible, std::memory_order_relaxed);
                    }
                },
                1);

            return totalVisible.load(std::memory_order_relaxed);
        }

      private:
        std::array<Plane, kPlaneCount> m_planes;
    };

} // namespace Spark::Graphics

#endif // SPARK_PLATFORM_WINDOWS
