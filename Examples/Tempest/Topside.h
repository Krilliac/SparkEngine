#pragma once

#include <stdexcept>

namespace Tempest
{
    // Ship.hlsli's fixed cargo and major deck structures, in hull-local metres.
    // The caller supplies absolute X. The moving box has its own collision pose.
    inline bool Topside(float side, float high, float along) noexcept
    {
        if (high < 7.f || high > 22.5f || side > 12.95f)
            return false;

        if (along >= -46.05f && along <= 66.05f)
        {
            // Nine stacks centred 12.5 m apart, with a 0.4 m gap between faces.
            const int j = int((along + 46.25f) / 12.5f) - 4;
            const float centre = 10.f + 12.5f * j;
            const float width = j == 4 ? 7.5f : (j == 3 ? 10.f : 12.5f);
            const float top = j == 4 ? 12.2f : (j == -3 || j == -1 || j == 1 ? 17.4f : 14.8f);
            return side <= width && high <= top && along >= centre - 6.05f && along <= centre + 6.05f;
        }

        // Keep the bridge wings and thin roof separate from the narrower house.
        return (side <= 9.4f && high <= 19.2f && along >= -63.4f && along <= -48.6f) ||
               (side <= 12.6f && high >= 19.2f && high <= 22.2f && along >= -61.4f && along <= -48.6f) ||
               (high >= 22.2f && along >= -61.8f && along <= -48.2f) ||
               (side <= 3.4f && high <= 22.2f && along >= -70.3f && along <= -63.7f);
    }

    inline void CheckTopside()
    {
        constexpr float widths[] = {12.5f, 12.5f, 12.5f, 12.5f, 12.5f, 12.5f, 12.5f, 10.f, 7.5f};
        constexpr float tops[] = {14.8f, 17.4f, 14.8f, 17.4f, 14.8f, 17.4f, 14.8f, 14.8f, 12.2f};
        for (int i = 0; i < 9; ++i)
        {
            const float centre = -40.f + 12.5f * i;
            if (!Topside(widths[i], tops[i], centre) || Topside(widths[i] + .01f, 8.f, centre) ||
                Topside(0, tops[i] + .01f, centre) || !Topside(0, 7, centre - 6.04f) ||
                !Topside(0, 7, centre + 6.04f) || Topside(0, 8, centre + 6.25f))
                throw std::runtime_error("static cargo silhouette or inter-stack gap mismatch");
        }
        if (!Topside(9.4f, 7, -56) || Topside(10, 18, -56) || !Topside(12.6f, 20, -55) || Topside(12.8f, 20, -55) ||
            !Topside(12.95f, 22.5f, -55) || Topside(0, 22.51f, -55) || Topside(0, 10, -47) || Topside(0, 6.99f, -56))
            throw std::runtime_error("wheelhouse overhang or deck clearance mismatch");
        if (!Topside(3.4f, 22.2f, -67) || Topside(3.41f, 12, -67) || Topside(0, 12, -63.55f) ||
            Topside(0, 22.21f, -67) || Topside(0, 8, -70.31f))
            throw std::runtime_error("funnel silhouette or clearance mismatch");
    }
} // namespace Tempest
