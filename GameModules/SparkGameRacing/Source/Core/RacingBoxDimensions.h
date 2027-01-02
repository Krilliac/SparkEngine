#pragma once

#include <Spark/NativeTypes.h>

namespace Racing
{
    // NativePhysics::CreateStaticBoxBody and CreateOffsetBoxBody take full side lengths in metres.
    // Pass them through unchanged. PhysicsShapeFactory halves them once for Jolt.
    inline XMFLOAT3 RacingBoxDimensions(float width, float height, float length)
    {
        return {width, height, length};
    }
} // namespace Racing
