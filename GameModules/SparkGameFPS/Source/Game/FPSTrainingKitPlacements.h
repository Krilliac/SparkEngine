#pragma once

#include <Spark/NativeTypes.h>
#include <iterator>

namespace SparkFPS
{
    /// Immutable placement value. String pointers borrow static literals and positions are stored by value.
    struct KitPlacement
    {
        const wchar_t* model;
        const char* name;
        DirectX::XMFLOAT3 position;
        float yaw;
    };
    inline constexpr KitPlacement TrainingKitPlacements[] = {
        {L"Models/FPS/Kit/spawn_pad.obj", "North_SpawnPad", {0.0f, 0.0f, -20.0f}, 0.0f},
        {L"Models/FPS/Kit/spawn_pad.obj", "South_SpawnPad", {0.0f, 0.0f, 20.0f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/spawn_pad.obj", "East_SpawnPad", {20.0f, 0.0f, 1.6f}, -DirectX::XM_PIDIV2},
        {L"Models/FPS/Kit/spawn_pad.obj", "West_SpawnPad", {-20.0f, 0.0f, 1.6f}, DirectX::XM_PIDIV2},
        {L"Models/FPS/Kit/cover_barrier.obj", "North_SpawnCover_1", {-4.0f, 0.0f, -16.0f}, 0.0f},
        {L"Models/FPS/Kit/cover_barrier.obj", "North_SpawnCover_2", {4.0f, 0.0f, -16.0f}, 0.0f},
        {L"Models/FPS/Kit/cover_barrier.obj", "South_SpawnCover_1", {-4.0f, 0.0f, 16.0f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/cover_barrier.obj", "South_SpawnCover_2", {4.0f, 0.0f, 16.0f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/weapon_rack.obj", "Alpha_WeaponRack_1", {-0.8f, 0.0f, -73.5f}, 0.0f},
        {L"Models/FPS/Kit/weapon_rack.obj", "Alpha_WeaponRack_2", {0.8f, 0.0f, -73.5f}, 0.0f},
        {L"Models/FPS/Kit/ammo_crate.obj", "Alpha_AmmoCrate_1", {-2.4f, 0.0f, -73.6f}, 0.0f},
        {L"Models/FPS/Kit/ammo_crate.obj", "Alpha_AmmoCrate_2", {2.4f, 0.0f, -73.6f}, 0.0f},
        {L"Models/FPS/Kit/weapon_rack.obj", "Bravo_WeaponRack_1", {-0.8f, 0.0f, 73.5f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/weapon_rack.obj", "Bravo_WeaponRack_2", {0.8f, 0.0f, 73.5f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/ammo_crate.obj", "Bravo_AmmoCrate_1", {-2.4f, 0.0f, 73.6f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/ammo_crate.obj", "Bravo_AmmoCrate_2", {2.4f, 0.0f, 73.6f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/target_dummy.obj", "Target_Dummy_1", {-58.0f, 0.0f, -7.5f}, DirectX::XM_PIDIV2},
        {L"Models/FPS/Kit/target_dummy.obj", "Target_Dummy_2", {-58.0f, 0.0f, -2.5f}, DirectX::XM_PIDIV2},
        {L"Models/FPS/Kit/target_dummy.obj", "Target_Dummy_3", {-58.0f, 0.0f, 2.5f}, DirectX::XM_PIDIV2},
        {L"Models/FPS/Kit/target_dummy.obj", "Target_Dummy_4", {-58.0f, 0.0f, 7.5f}, DirectX::XM_PIDIV2},
        // Foreground cover, middle-distance targets and a raised communications silhouette
        // frame the normal authored spawn view without replacing its player camera.
        {L"Models/FPS/Kit/radar_terminal.obj", "Arena_CommandTerminal", {6.0f, 0.0f, -12.0f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/ammo_crate.obj", "Arena_SupplyLeft", {-5.5f, 0.0f, -12.5f}, 0.25f},
        {L"Models/FPS/Kit/ammo_crate.obj", "Arena_SupplyRight", {-4.74f, 0.0f, -12.48f}, -0.15f},
        {L"Models/FPS/Kit/target_dummy.obj", "Arena_LaneTargetLeft", {-4.75f, 0.0f, -3.52f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/target_dummy.obj", "Arena_LaneTargetRight", {5.2f, 0.0f, 1.5f}, DirectX::XM_PI},
        {L"Models/FPS/Kit/cover_barrier.obj", "Arena_ForwardCoverLeft", {-7.0f, 0.0f, -7.0f}, 0.35f},
        {L"Models/FPS/Kit/cover_barrier.obj", "Arena_ForwardCoverRight", {7.0f, 0.0f, -2.0f}, -0.35f},
        {L"Models/FPS/Kit/weapon_rack.obj", "Arena_EquipmentWall", {-8.5f, 0.0f, -10.0f}, 0.5f},
        // Face the two service lanes toward the north spawn, leaving the central firing line clear.
        {L"Models/FPS/Kit/fps_tactical_command_bunker.obj", "Arena_CommandBunker", {-12.5f, 0, 4.8f}, 2.7f},
        {L"Models/FPS/Kit/fps_armory_supply_gantry.obj", "Arena_ArmoryGantry", {12.0f, 0, -4.0f}, 3.64f},
        {L"Models/FPS/Kit/fps_range_target_carousel.obj", "Arena_RangeCarousel", {-12.0f, 0, -5.5f}, 0.7f},
    };

    /// Run on the game thread. The callback borrows immutable placement values for this call only.
    /// No allocation, ownership transfer or retained callback is performed.
    template <typename Place> void ForEachTrainingKitPlacement(Place&& place)
    {
        for (const auto& placement : TrainingKitPlacements)
        {
            place(placement);
        }
    }
} // namespace SparkFPS
