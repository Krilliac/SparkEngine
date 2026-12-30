/**
 * @file LightingSystemInternalWindowsCulling.cpp
 * @brief Windows/D3D11 light culling and shadow matrix math for LightingSystem
 *
 * CullLights / CalculateCSMSplits / CalculateLightMatrix split out of
 * LightingSystemInternalWindows.cpp (which keeps constant buffer creation,
 * shadow map management, and per-frame buffer updates). Linux stubs live in
 * LightingSystemInternalLinux.cpp.
 */
#include "Core/Platform.h"
#ifdef SPARK_PLATFORM_WINDOWS

#include "LightingSystem.h"
#include "ShadowCascadeMath.h"
#include "../Utils/LogMacros.h"

#include <windows.h>
#include <d3d11_1.h>
#include <wrl.h>

#include <algorithm>
#include <cfloat>
#include <cmath>

using namespace DirectX;

void LightingSystem::CullLights(const XMMATRIX& viewMatrix, const XMMATRIX& projMatrix)
{
    // Build the six frustum planes from the view-projection matrix
    // Planes are extracted from the combined VP matrix in clip space
    XMMATRIX viewProj = XMMatrixMultiply(viewMatrix, projMatrix);

    XMFLOAT4X4 vp;
    XMStoreFloat4x4(&vp, viewProj);

    // Extract frustum planes (Gribb/Hartmann method)
    // Each plane as (A, B, C, D) where Ax + By + Cz + D >= 0 means inside
    XMFLOAT4 planes[6];

    // Left plane
    planes[0] = XMFLOAT4(vp._14 + vp._11, vp._24 + vp._21, vp._34 + vp._31, vp._44 + vp._41);

    // Right plane
    planes[1] = XMFLOAT4(vp._14 - vp._11, vp._24 - vp._21, vp._34 - vp._31, vp._44 - vp._41);

    // Bottom plane
    planes[2] = XMFLOAT4(vp._14 + vp._12, vp._24 + vp._22, vp._34 + vp._32, vp._44 + vp._42);

    // Top plane
    planes[3] = XMFLOAT4(vp._14 - vp._12, vp._24 - vp._22, vp._34 - vp._32, vp._44 - vp._42);

    // Near plane
    planes[4] = XMFLOAT4(vp._13, vp._23, vp._33, vp._43);

    // Far plane
    planes[5] = XMFLOAT4(vp._14 - vp._13, vp._24 - vp._23, vp._34 - vp._33, vp._44 - vp._43);

    // Normalize all planes
    for (int i = 0; i < 6; ++i)
    {
        XMVECTOR normalLength = XMVector3Length(XMVectorSet(planes[i].x, planes[i].y, planes[i].z, 0.0f));
        float len = XMVectorGetX(normalLength);
        if (len > 0.0f)
        {
            planes[i].x /= len;
            planes[i].y /= len;
            planes[i].z /= len;
            planes[i].w /= len;
        }
    }

    // Rebuild light data array with only visible lights
    m_lightDataArray.clear();
    m_lightDataArray.reserve(m_lights.size());
    uint32_t visibleCount = 0;

    for (const auto& light : m_lights)
    {
        if (!light || !light->IsEnabled())
        {
            continue;
        }

        bool visible = true;

        // Directional and environment lights are always visible
        if (light->GetType() == LightType::Point || light->GetType() == LightType::Spot ||
            light->GetType() == LightType::Area)
        {
            const XMFLOAT3& pos = light->GetPosition();
            float range = light->GetRange();

            // Test the light's bounding sphere against each frustum plane
            for (int i = 0; i < 6; ++i)
            {
                float distance = planes[i].x * pos.x + planes[i].y * pos.y + planes[i].z * pos.z + planes[i].w;

                // If the sphere is entirely behind any plane, cull it
                if (distance < -range)
                {
                    visible = false;
                    break;
                }
            }
        }

        if (visible)
        {
            m_lightDataArray.push_back(light->GetShaderData());
            visibleCount++;
        }
    }

    m_metrics.visibleLights = visibleCount;
    m_metrics.culledLights = m_metrics.activeLights - visibleCount;
    SPARK_LOG_TRACE(Spark::LogCategory::Graphics, "LightCull: %u visible, %u culled of %u total", visibleCount,
                    m_metrics.culledLights, m_metrics.activeLights);
}

void LightingSystem::CalculateCSMSplits(float nearPlane, float farPlane, CascadedShadowMap& csm)
{
    Spark::Graphics::SanitizeDepthRange(nearPlane, farPlane);
    csm.cascadeCount = std::clamp(csm.cascadeCount, 1u, static_cast<uint32_t>(CascadedShadowMap::MAX_CASCADES));
    csm.splitLambda = std::isfinite(csm.splitLambda) ? std::clamp(csm.splitLambda, 0.0f, 1.0f) : 0.5f;
    csm.splitDistances.clear();
    csm.splitDistances.resize(csm.cascadeCount + 1);

    for (uint32_t i = 0; i < csm.cascadeCount; ++i)
    {
        float p = static_cast<float>(i + 1) / static_cast<float>(csm.cascadeCount);
        csm.splitDistances[i + 1] = Spark::Graphics::CascadeSplit(nearPlane, farPlane, p, csm.splitLambda);
    }

    csm.splitDistances[0] = nearPlane;
    csm.splitDistances.back() = farPlane;
}

XMMATRIX LightingSystem::CalculateLightMatrix(const Light& light, const XMMATRIX& viewMatrix, float nearPlane,
                                              float farPlane, uint32_t shadowResolution)
{
    // For non-directional lights, use the basic light matrix
    if (light.GetType() != LightType::Directional)
    {
        return light.GetLightMatrix();
    }
    Spark::Graphics::SanitizeDepthRange(nearPlane, farPlane);

    // For directional lights, compute a tight-fitting orthographic projection
    // that encompasses the view frustum slice [nearPlane, farPlane].

    // Keep camera translation out of the footprint. Adding it to every corner
    // before subtraction makes the measured extent jitter at large world offsets.
    const float determinant = XMVectorGetX(XMMatrixDeterminant(viewMatrix));
    if (!std::isfinite(determinant) || std::abs(determinant) < 1e-8f)
    {
        return XMMatrixIdentity();
    }
    XMMATRIX invView = XMMatrixInverse(nullptr, viewMatrix);

    // Extract forward, right, up from the inverse view matrix
    XMVECTOR camRight = invView.r[0];
    XMVECTOR camUp = invView.r[1];
    XMVECTOR camForward = invView.r[2];
    XMVECTOR camPos = invView.r[3];

    // Use a default FOV of 60 degrees and 16:9 aspect if we cannot extract them
    float fovY = XM_PI / 3.0f;
    float aspect = 16.0f / 9.0f;

    float nearHeight = 2.0f * nearPlane * std::tan(fovY * 0.5f);
    float nearWidth = nearHeight * aspect;
    float farHeight = 2.0f * farPlane * std::tan(fovY * 0.5f);
    float farWidth = farHeight * aspect;

    XMVECTOR nearCenter = XMVectorScale(camForward, nearPlane);
    XMVECTOR farCenter = XMVectorScale(camForward, farPlane);

    // Compute the 8 frustum corners
    XMVECTOR frustumCorners[8];
    // Near plane corners
    frustumCorners[0] = XMVectorAdd(
        nearCenter, XMVectorAdd(XMVectorScale(camUp, nearHeight * 0.5f), XMVectorScale(camRight, -nearWidth * 0.5f)));
    frustumCorners[1] = XMVectorAdd(
        nearCenter, XMVectorAdd(XMVectorScale(camUp, nearHeight * 0.5f), XMVectorScale(camRight, nearWidth * 0.5f)));
    frustumCorners[2] = XMVectorAdd(
        nearCenter, XMVectorAdd(XMVectorScale(camUp, -nearHeight * 0.5f), XMVectorScale(camRight, -nearWidth * 0.5f)));
    frustumCorners[3] = XMVectorAdd(
        nearCenter, XMVectorAdd(XMVectorScale(camUp, -nearHeight * 0.5f), XMVectorScale(camRight, nearWidth * 0.5f)));
    // Far plane corners
    frustumCorners[4] = XMVectorAdd(
        farCenter, XMVectorAdd(XMVectorScale(camUp, farHeight * 0.5f), XMVectorScale(camRight, -farWidth * 0.5f)));
    frustumCorners[5] = XMVectorAdd(
        farCenter, XMVectorAdd(XMVectorScale(camUp, farHeight * 0.5f), XMVectorScale(camRight, farWidth * 0.5f)));
    frustumCorners[6] = XMVectorAdd(
        farCenter, XMVectorAdd(XMVectorScale(camUp, -farHeight * 0.5f), XMVectorScale(camRight, -farWidth * 0.5f)));
    frustumCorners[7] = XMVectorAdd(
        farCenter, XMVectorAdd(XMVectorScale(camUp, -farHeight * 0.5f), XMVectorScale(camRight, farWidth * 0.5f)));

    // Fixed world-space origin is essential: a centroid-following XY origin
    // would cancel projection snapping as the camera moves between texels.
    const XMFLOAT3& lightDir = light.GetDirection();
    const auto basis = Spark::Graphics::BuildLightBasis({lightDir.x, lightDir.y, lightDir.z});
    const XMVECTOR lightDirVec = XMVectorSet(basis.forward[0], basis.forward[1], basis.forward[2], 0.0f);
    const XMVECTOR lightUp = XMVectorSet(basis.up[0], basis.up[1], basis.up[2], 0.0f);
    const XMMATRIX lightView = XMMatrixLookAtLH(XMVectorZero(), lightDirVec, lightUp);

    // Step 4: Transform frustum corners into light space and find AABB
    float minX = FLT_MAX, maxX = -FLT_MAX;
    float minY = FLT_MAX, maxY = -FLT_MAX;
    float minZ = FLT_MAX, maxZ = -FLT_MAX;

    for (int i = 0; i < 8; ++i)
    {
        XMVECTOR transformed = XMVector3TransformCoord(frustumCorners[i], lightView);
        float tx = XMVectorGetX(transformed);
        float ty = XMVectorGetY(transformed);
        float tz = XMVectorGetZ(transformed);

        minX = std::min(minX, tx);
        maxX = std::max(maxX, tx);
        minY = std::min(minY, ty);
        maxY = std::max(maxY, ty);
        minZ = std::min(minZ, tz);
        maxZ = std::max(maxZ, tz);
    }

    // Expand the Z range to capture shadow casters behind the camera frustum
    const XMVECTOR origin = XMVector3TransformCoord(camPos, lightView);
    const float zRange = maxZ - minZ;
    minZ += XMVectorGetZ(origin) - zRange * 0.5f;
    maxZ += XMVectorGetZ(origin);

    const auto bounds = Spark::Graphics::SnapOrthographicBounds(minX, maxX, minY, maxY, shadowResolution,
                                                                XMVectorGetX(origin), XMVectorGetY(origin));
    if (!std::isfinite(minZ) || !std::isfinite(maxZ) || maxZ <= minZ)
    {
        minZ = -farPlane;
        maxZ = farPlane;
    }
    XMMATRIX lightProj =
        XMMatrixOrthographicOffCenterLH(bounds.minX, bounds.maxX, bounds.minY, bounds.maxY, minZ, maxZ);

    return XMMatrixMultiply(lightView, lightProj);
}

#endif // SPARK_PLATFORM_WINDOWS
