#pragma once

#include "../../Core/Platform.h"

#include <cmath>

namespace Spark::Animation::PoseValidation
{
    inline bool IsFinite(const DirectX::XMFLOAT3& value)
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    // Accumulate in double so squaring any finite float, including FLT_MAX, is representable.
    [[nodiscard]] inline bool Normalize(DirectX::XMFLOAT4& q)
    {
        const double x = q.x, y = q.y, z = q.z, w = q.w;
        const double norm = std::sqrt(x * x + y * y + z * z + w * w);
        if (!std::isfinite(norm) || norm == 0.0)
        {
            return false;
        }
        q = {static_cast<float>(x / norm), static_cast<float>(y / norm), static_cast<float>(z / norm),
             static_cast<float>(w / norm)};
        return true;
    }
} // namespace Spark::Animation::PoseValidation
