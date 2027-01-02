/**
 * @file TFSquadHUDInternal.h
 * @brief Shared internals for the TFSquadHUD*.cpp split parts: the squad
 *        accent color used by both the squadmate list (TFSquadHUD.cpp) and
 *        the waypoint world beacon (TFSquadHUDBeacon.cpp). Include only from
 *        the TFSquadHUD translation units.
 */
#pragma once

#ifdef SPARK_HAS_IMGUI
#include "UI/TFUiCommon.h"
#include <imgui.h>
#endif

namespace Terrafront
{
    namespace SquadHudDetail
    {

#ifdef SPARK_HAS_IMGUI

        /// Squad accent — matches the TFNameplates squadmate tint so "squad
        /// green" reads as one color across plates, list, and beacon.
        inline ImU32 SquadCol(int a8)
        {
            return TFUi::Ink(TFUi::Role::Success, a8);
        }

#endif // SPARK_HAS_IMGUI

    } // namespace SquadHudDetail
} // namespace Terrafront
