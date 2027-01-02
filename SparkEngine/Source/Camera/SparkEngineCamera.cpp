/**
 * @file SparkEngineCamera.cpp
 * @brief Core camera movement, rotation, and matrix update implementation
 *
 * Movement, rotation, zoom, transition, and thread-safe state access methods.
 * The Console_* integration methods live in SparkEngineCameraConsoleOps.cpp;
 * shared logging helpers live in SparkEngineCameraInternal.h.
 */

#include "SparkEngineCamera.h"
#include "CameraMath.h"
#include "../Core/Platform.h"
#include "Utils/Assert.h"
#include "../Utils/Validate.h"
#include "SparkEngineCameraInternal.h"
#include <cmath>
#include <string>

using namespace DirectX;

void SparkEngineCamera::Initialize(float aspectRatio)
{
    SPARK_TRACE_ENTER(Spark::LogCategory::Graphics);
    SPARK_LOG_INFO(Spark::LogCategory::Graphics, "SparkEngineCamera::Initialize called. aspectRatio=%f", aspectRatio);

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (Spark::CameraMath::ValidAspect(aspectRatio))
        {
            m_aspectRatio = aspectRatio;
        }
        UpdateProjectionMatrix();
        UpdateViewMatrix();
    }
    NotifyStateChange();

    LOG_TO_CONSOLE_IMMEDIATE(L"Camera initialized with aspect ratio.", L"INFO");
}

void SparkEngineCamera::UpdateViewMatrix()
{
    // Public camera setters also rebuild the view through this path.
    if (!Spark::CameraMath::ValidPosition(m_position.x, m_position.y, m_position.z))
    {
        m_position = XMFLOAT3(0, 0, 0);
    }
    constexpr float limit = Spark::CameraMath::MaxPitch;
    m_pitch = std::isfinite(m_pitch) ? std::clamp(m_pitch, -limit, limit) : 0.0f;
    m_yaw = std::isfinite(m_yaw) ? std::fmod(m_yaw, XM_2PI) : 0.0f;
    m_roll = std::isfinite(m_roll) ? std::fmod(m_roll, XM_2PI) : 0.0f;

    // Build rotation matrix
    XMMATRIX rot = XMMatrixRotationRollPitchYaw(m_pitch, m_yaw, m_roll);

    // Transform basis vectors
    XMVECTOR fb = XMVector3TransformCoord(XMVectorSet(0, 0, 1, 0), rot);
    XMVECTOR rb = XMVector3TransformCoord(XMVectorSet(1, 0, 0, 0), rot);
    XMVECTOR ub = XMVector3TransformCoord(XMVectorSet(0, 1, 0, 0), rot);

    // Store updated basis
    XMStoreFloat3(&m_forward, fb);
    XMStoreFloat3(&m_right, rb);
    XMStoreFloat3(&m_up, ub);

    // Compute view matrix
    XMVECTOR pos = XMLoadFloat3(&m_position);
    // Adding a unit direction to a large world position can round back to the eye.
#ifdef SPARK_PLATFORM_WINDOWS
    m_viewMatrix = XMMatrixLookToLH(pos, fb, ub);
#else
    const float scale = (std::max)({1.0f, std::abs(m_position.x), std::abs(m_position.y), std::abs(m_position.z)});
    m_viewMatrix = XMMatrixLookAtLH(pos, pos + XMVectorScale(fb, scale * 0.001f + 1.0f), ub);
#endif
}

void SparkEngineCamera::UpdateProjectionMatrix()
{
    Spark::CameraMath::SanitizeProjection(m_defaultFov, m_aspectRatio, m_nearPlane, m_farPlane);
    m_projectionMatrix = XMMatrixPerspectiveFovLH(m_defaultFov, m_aspectRatio, m_nearPlane, m_farPlane);
}

void SparkEngineCamera::Update(float deltaTime)
{
    if (!std::isfinite(deltaTime) || deltaTime < 0.0f)
    {
        return;
    }

    // Process smooth transition if active. m_isTransitioning is written under
    // m_stateMutex, so read it under the lock too (an unlocked pre-check would be a
    // data race and could observe a torn transition start).
    bool didTransition = false;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        if (m_isTransitioning)
        {
            m_transitionElapsed = (std::min)(m_transitionElapsed + deltaTime, m_transitionDuration);
            const float t = Spark::CameraMath::TransitionWeight(m_transitionElapsed, m_transitionDuration);
            m_position = XMFLOAT3(std::lerp(m_transitionStart.x, m_transitionEnd.x, t),
                                  std::lerp(m_transitionStart.y, m_transitionEnd.y, t),
                                  std::lerp(m_transitionStart.z, m_transitionEnd.z, t));

            if (m_transitionElapsed >= m_transitionDuration)
            {
                m_position = m_transitionEnd;
                m_isTransitioning = false;
            }
            didTransition = true;
        }
        UpdateViewMatrix();
    }

    // Fire the callback outside the lock (see NotifyStateChange).
    if (didTransition)
    {
        NotifyStateChange();
    }
}

void SparkEngineCamera::MoveForward(float amount)
{
    if (!std::isfinite(amount))
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    XMVECTOR p = XMLoadFloat3(&m_position);
    XMVECTOR f = XMLoadFloat3(&m_forward);
    p = XMVectorAdd(p, XMVectorScale(f, amount * m_moveSpeed));
    XMFLOAT3 next;
    XMStoreFloat3(&next, p);
    if (!Spark::CameraMath::ValidPosition(next.x, next.y, next.z))
    {
        return;
    }
    m_position = next;
    UpdateViewMatrix();
}

void SparkEngineCamera::MoveRight(float amount)
{
    if (!std::isfinite(amount))
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    XMVECTOR p = XMLoadFloat3(&m_position);
    XMVECTOR r = XMLoadFloat3(&m_right);
    p = XMVectorAdd(p, XMVectorScale(r, amount * m_moveSpeed));
    XMFLOAT3 next;
    XMStoreFloat3(&next, p);
    if (!Spark::CameraMath::ValidPosition(next.x, next.y, next.z))
    {
        return;
    }
    m_position = next;
    UpdateViewMatrix();
}

void SparkEngineCamera::MoveUp(float amount)
{
    if (!std::isfinite(amount))
    {
        return;
    }

    std::lock_guard<std::mutex> lock(m_stateMutex);
    XMVECTOR p = XMLoadFloat3(&m_position);
    XMVECTOR u = XMLoadFloat3(&m_up);
    p = XMVectorAdd(p, XMVectorScale(u, amount * m_moveSpeed));
    XMFLOAT3 next;
    XMStoreFloat3(&next, p);
    if (!Spark::CameraMath::ValidPosition(next.x, next.y, next.z))
    {
        return;
    }
    m_position = next;
    UpdateViewMatrix();
}

void SparkEngineCamera::Pitch(float angle)
{
    // **ENHANCED: Apply mouse sensitivity and Y-inversion from console**
    if (!std::isfinite(angle))
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        float adjustedAngle = angle * m_rotationSpeed * m_mouseSensitivity;
        if (!std::isfinite(adjustedAngle))
        {
            return;
        }
        if (m_invertY)
        {
            adjustedAngle = -adjustedAngle;
        }

        m_pitch = std::clamp(m_pitch + adjustedAngle, -Spark::CameraMath::MaxPitch, Spark::CameraMath::MaxPitch);
        UpdateViewMatrix();
    }
    NotifyStateChange();
}

void SparkEngineCamera::Yaw(float angle)
{
    // **ENHANCED: Apply mouse sensitivity from console**
    if (!std::isfinite(angle))
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        float adjustedAngle = angle * m_rotationSpeed * m_mouseSensitivity;
        if (!std::isfinite(adjustedAngle))
        {
            return;
        }

        // Wrap into [0, 2*PI). std::fmod handles deltas larger than 2*PI in a single
        // call (a single subtraction would leave the angle out of range).
        m_yaw = std::fmod(m_yaw + adjustedAngle, XM_2PI);
        if (m_yaw < 0.0f)
        {
            m_yaw += XM_2PI;
        }
        UpdateViewMatrix();
    }
    NotifyStateChange();
}

void SparkEngineCamera::Roll(float angle)
{
    LOG_TO_CONSOLE(std::wstring(L"SparkEngineCamera::Roll called. angle=") + std::to_wstring(angle), L"OPERATION");
    if (!std::isfinite(angle))
    {
        return;
    }

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        // Wrap into [0, 2*PI); std::fmod handles multi-revolution deltas.
        const float delta = angle * m_rotationSpeed;
        if (!std::isfinite(delta))
        {
            return;
        }
        m_roll = std::fmod(m_roll + delta, XM_2PI);
        if (m_roll < 0.0f)
        {
            m_roll += XM_2PI;
        }
        UpdateViewMatrix();
    }
    NotifyStateChange();
}

void SparkEngineCamera::SetZoom(bool enabled)
{
    LOG_TO_CONSOLE(std::wstring(L"SparkEngineCamera::SetZoom called. enabled=") + std::to_wstring(enabled),
                   L"OPERATION");

    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        float& fov = enabled ? m_zoomedFov : m_defaultFov;
        Spark::CameraMath::SanitizeProjection(fov, m_aspectRatio, m_nearPlane, m_farPlane);

        m_projectionMatrix = XMMatrixPerspectiveFovLH(fov, m_aspectRatio, m_nearPlane, m_farPlane);
    }
    NotifyStateChange();

    LOG_TO_CONSOLE(L"Camera zoom set.", L"INFO");
}

void SparkEngineCamera::NotifyStateChange()
{
    // Snapshot the callback under the lock, then invoke it OUTSIDE the lock.
    // The callback is arbitrary client code that commonly re-enters the camera
    // (e.g. Console_GetState -> GetStateThreadSafe re-locks m_stateMutex); firing
    // it while holding the non-recursive m_stateMutex would self-deadlock.
    std::function<void()> callback;
    {
        std::lock_guard<std::mutex> lock(m_stateMutex);
        callback = m_stateCallback;
    }
    if (callback)
    {
        callback();
    }
}

SparkEngineCamera::CameraState SparkEngineCamera::GetStateThreadSafe() const
{
    std::lock_guard<std::mutex> lock(m_stateMutex);
    CameraState state;
    state.position = m_position;
    state.rotation = XMFLOAT3(XMConvertToDegrees(m_pitch), XMConvertToDegrees(m_yaw), XMConvertToDegrees(m_roll));
    state.forward = m_forward;
    state.right = m_right;
    state.up = m_up;
    state.moveSpeed = m_moveSpeed;
    state.rotationSpeed = m_rotationSpeed;
    state.mouseSensitivity = m_mouseSensitivity;
    state.defaultFov = XMConvertToDegrees(m_defaultFov);
    state.zoomedFov = XMConvertToDegrees(m_zoomedFov);

    XMFLOAT4X4 proj{};
    XMStoreFloat4x4(&proj, m_projectionMatrix);
    const float currentFovRad = (proj._22 > 1e-6f) ? (2.0f * std::atan(1.0f / proj._22)) : m_defaultFov;
    state.currentFov = XMConvertToDegrees(currentFovRad);

    state.aspectRatio = m_aspectRatio;
    state.nearPlane = m_nearPlane;
    state.farPlane = m_farPlane;
    state.invertY = m_invertY;
    state.smoothMovement = m_smoothMovement;
    state.isZoomed = (std::abs(m_zoomedFov - m_defaultFov) > 1e-4f) &&
                     (std::abs(currentFovRad - m_zoomedFov) < std::abs(currentFovRad - m_defaultFov));
    return state;
}
