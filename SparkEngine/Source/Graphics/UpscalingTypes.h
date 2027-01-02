/**
 * @file UpscalingTypes.h
 * @brief Compatibility include for the shared upscaling types.
 *
 * UpscalingSystem and DynamicQualityScaler use the definitions in
 * DynamicQualityTypes.h. Keep one layout and one resolution calculation
 * even if callers include both public headers.
 */

#pragma once

#include "DynamicQualityTypes.h"
