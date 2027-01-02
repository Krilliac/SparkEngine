/**
 * @file BoundingSphere.h
 * @brief Shared collision bounds used by the physics runtime and module projectiles.
 *
 * A value type with no owned resources. Callers synchronize writes. The engine
 * physics library supplies Transform when a consumer needs matrix transforms.
 */
#pragma once

#include <Spark/NativeTypes.h>

/**
 * @brief Bounding sphere for collision detection
 *
 * Represents a 3D sphere defined by center point and radius.
 * Often used for fast collision detection due to simple math.
 */
struct BoundingSphere
{
    XMFLOAT3 Center; ///< Center point of the sphere
    float Radius;    ///< Radius of the sphere

    /**
     * @brief Default constructor creating a unit sphere at origin
     */
    BoundingSphere() : Center(0, 0, 0), Radius(1) {}

    /**
     * @brief Constructor with explicit center and radius
     * @param c Center point of the sphere
     * @param r Radius of the sphere
     */
    BoundingSphere(const XMFLOAT3& c, float r) : Center(c), Radius(r) {}

    /**
     * @brief Transform the bounding sphere by a matrix
     * @param transform 4x4 transformation matrix to apply
     * @note Only uniform scaling is properly supported for spheres
     */
    void Transform(const XMMATRIX& transform);
};
