#pragma once

#include <span>
#include <vector>

// Three float4s in the shader's structured buffer. The first Count records
// carry shard poses. Next are HitCapacity group headers with a positive
// halfLength when occupied and {halfWidth, halfDepth} = {absolute offset,
// count}. The payload holds world contact, size in metres and
// rotation = {film seconds, mass in kg, closing m/s, stable seed}.
struct Shard
{
    float center[3], halfLength;
    float rotation[4];
    float halfWidth, halfDepth, material, heat;
};
static_assert(sizeof(Shard) == 48);

struct ImpactGroup
{
    unsigned firstTick, lastTick, slot = 0;
    std::vector<Shard> members;
};

class Fracture
{
public:
    static constexpr unsigned Count = 48 + 2000 + 12 * 512;
    static constexpr unsigned HitCapacity = 2048;
    static constexpr unsigned CullCount = Count + HitCapacity;
    static constexpr unsigned PayloadCapacity = 24576;
    static constexpr unsigned SampleCount = CullCount + PayloadCapacity;
    // All tiles' shard masks precede the impact masks and HitCapacity winner indices.
    static constexpr unsigned WordsPerTile = Count / 32 + HitCapacity / 32;
    static_assert(Count == 8192 && CullCount == 10240 && WordsPerTile == 320);
    Fracture();
    void Sample(float absoluteSeconds, std::span<Shard> out) const;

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
    std::vector<ImpactGroup> impacts;
};
