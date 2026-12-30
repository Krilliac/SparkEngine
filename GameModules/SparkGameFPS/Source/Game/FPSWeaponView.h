/**
 * @file FPSWeaponView.h
 * @brief Camera-relative first-person transforms shared by the FPS player and CPU verification.
 */
#pragma once

#include <Spark/NativeTypes.h>
#include <Spark/WeaponTypes.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace SparkFPS::WeaponView
{
    // The SDK weapon enum is sparse. Never index an array with a loadout value.
    enum class Family : std::size_t
    {
        Carbine,
        Compact,
        Sidearm,
        Scatter,
        Marksman,
        Launcher,
        Rotary,
        Count
    };

    inline constexpr std::array Models{
        L"Models/FPS/Volt/kite.obj",   L"Models/FPS/Volt/swift.obj", L"Models/FPS/Volt/beacon.obj",
        L"Models/FPS/Volt/forge.obj",  L"Models/FPS/Volt/perch.obj", L"Models/FPS/Volt/atlas.obj",
        L"Models/FPS/Volt/vortex.obj",
    };
    static_assert(Models.size() == static_cast<std::size_t>(Family::Count));

    constexpr Family Select(SparkEditor::WeaponType type)
    {
        using SparkEditor::WeaponType;
        switch (type)
        {
        case WeaponType::RIFLE:
        case WeaponType::ASSAULT_RIFLE:
        case WeaponType::PLASMA_RIFLE:
            return Family::Carbine;
        case WeaponType::SUBMACHINE_GUN:
            return Family::Compact;
        case WeaponType::SHOTGUN:
            return Family::Scatter;
        case WeaponType::SNIPER_RIFLE:
        case WeaponType::RAILGUN:
            return Family::Marksman;
        case WeaponType::ROCKET_LAUNCHER:
        case WeaponType::GRENADE_LAUNCHER:
            return Family::Launcher;
        case WeaponType::MACHINE_GUN:
        case WeaponType::MINIGUN:
            return Family::Rotary;
        case WeaponType::PISTOL:
        default:
            return Family::Sidearm;
        }
    }

    inline float Unit(float value)
    {
        return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 0.0f;
    }

    inline float ApproachAim(float current, bool aiming, float dt)
    {
        current = Unit(current);
        if (!std::isfinite(dt) || dt <= 0.0f)
        {
            return current;
        }
        const float target = aiming ? 1.0f : 0.0f;
        return target + (current - target) * std::exp(-16.0f * dt);
    }

    struct Motion
    {
        float aim;
        float kick;
        float reloadProgress;
        float stride;
        float speed;
    };

    inline DirectX::XMMATRIX World(const DirectX::XMMATRIX& view, const Motion& motion)
    {
        using namespace DirectX;
        const float hip = 1.0f - Unit(motion.aim);
        const float kick = Unit(motion.kick);
        const float reload = std::sin(XM_PI * Unit(motion.reloadProgress));
        const float stride = std::isfinite(motion.stride) ? motion.stride : 0.0f;
        const float walking = hip * Unit(motion.speed / 4.0f);
        const float x = 0.19f * hip - 0.032f * reload + 0.008f * walking * std::sin(stride);
        // The center of the open optic is 112 mm above the shared receiver pivot.
        const float y =
            -0.112f - 0.086f * hip + 0.011f * kick - 0.019f * reload - 0.010f * walking * std::abs(std::cos(stride));
        const float z = 0.435f - 0.048f * Unit(motion.aim) - 0.043f * kick;
        const float pitch = -0.045f * hip - 0.052f * kick + 0.115f * reload;
        const float yaw = -0.19f * hip - 0.14f * reload;
        const float roll = -0.065f * hip + 0.82f * reload;
        // Row vectors. The inverse view contributes the camera translation exactly once.
        return XMMatrixRotationRollPitchYaw(pitch, yaw, roll) * XMMatrixTranslation(x, y, z) *
               XMMatrixInverse(nullptr, view);
    }

    inline DirectX::XMMATRIX Projection(const DirectX::XMMATRIX& scene)
    {
        using namespace DirectX;
        const float sx = XMVectorGetX(scene.r[0]);
        const float sy = XMVectorGetY(scene.r[1]);
        const float ratio = sx > 0.0f ? sy / sx : 0.0f;
        const float aspect = std::isfinite(ratio) && ratio > 0.0f ? ratio : 16.0f / 9.0f;
        // Fixed vertical field of view across sprint/zoom. Restrict the projected depth
        // to the nearest 3.5 percent, retaining self-occlusion without clearing scene depth.
        return XMMatrixPerspectiveFovLH(58.0f * XM_PI / 180.0f, aspect, 0.025f, 3.5f) *
               XMMatrixScaling(1.0f, 1.0f, 0.035f);
    }
} // namespace SparkFPS::WeaponView
