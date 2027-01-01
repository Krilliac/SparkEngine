#pragma once
#include "Kit.h"

namespace Inferno
{
    constexpr size_t MaxVertices = 1600000;
    using FireField = std::array<DirectX::XMFLOAT4, 2*96*96>;
    namespace Alpine
    {
        inline float Ground(float x, float z)
        {
            float ridge = Ease((std::max(std::abs(x), std::abs(z))-38)/46);
            return .48f*std::sin(x*.19f+z*.13f)+.36f*std::cos(z*.43f-x*.09f)
                 + .11f*std::sin(x*.62f+z*.7f)
                 + ridge*(18+7*std::sin(x*.12f+z*.06f)+4*std::cos(z*.31f+x*.25f)+2*std::sin(x*.53f+z*.29f));
        }
    }
}
