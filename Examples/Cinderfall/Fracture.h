#pragma once

#include <vector>

// Three float4s in the shader's structured buffer. Rotations are xyzw.
struct Shard
{
    float center[3], halfLength;
    float rotation[4];
    float halfWidth, halfDepth, material, heat;
};
static_assert(sizeof(Shard) == 48);

class Fracture
{
public:
    static constexpr unsigned Count = 48 + 2000 + 12 * 512;
    Fracture();
    void Sample(float absoluteSeconds, Shard* out) const;

private:
    struct Pose
    {
        float x, y, z;
        float qx, qy, qz, qw;
    };
    struct Piece
    {
        unsigned birth;
        float length, width, depth, material;
    };
    std::vector<Piece> pieces;
    std::vector<Pose> frames;
};
