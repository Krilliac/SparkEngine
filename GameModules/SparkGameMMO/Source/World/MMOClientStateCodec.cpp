/**
 * @file MMOClientStateCodec.cpp
 * @brief Client EntityStateUpdate state request decode and plausibility bounds.
 */

#include "MMOClientStateCodec.h"

#ifdef ENABLE_NETWORKING

#include <cmath>
#include <cstring>

namespace MMO
{
    namespace
    {
        uint16_t ReadLeUint16(std::span<const uint8_t> data, std::size_t& offset)
        {
            const uint16_t value = static_cast<uint16_t>(data[offset]) | (static_cast<uint16_t>(data[offset + 1]) << 8);
            offset += 2;
            return value;
        }

        uint32_t ReadLeUint32(std::span<const uint8_t> data, std::size_t& offset)
        {
            uint32_t value = 0;
            for (int i = 0; i < 4; ++i)
            {
                value |= static_cast<uint32_t>(data[offset++]) << (i * 8);
            }
            return value;
        }

        float ReadLeFloat(std::span<const uint8_t> data, std::size_t& offset)
        {
            const uint32_t bits = ReadLeUint32(data, offset);
            float value = 0.0f;
            std::memcpy(&value, &bits, sizeof(float));
            return value;
        }

        DirectX::XMFLOAT3 ReadLeVector3(std::span<const uint8_t> data, std::size_t& offset)
        {
            const float x = ReadLeFloat(data, offset);
            const float y = ReadLeFloat(data, offset);
            const float z = ReadLeFloat(data, offset);
            return {x, y, z};
        }

        bool IsFiniteVector(const DirectX::XMFLOAT3& value)
        {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        }

        bool IsPlausibleCoordinate(const DirectX::XMFLOAT3& value)
        {
            return IsFiniteVector(value) && std::abs(value.x) <= kMaxClientCoordinate &&
                   std::abs(value.y) <= kMaxClientCoordinate && std::abs(value.z) <= kMaxClientCoordinate;
        }

        bool IsPlausibleRotation(const DirectX::XMFLOAT3& value)
        {
            return IsFiniteVector(value) && std::abs(value.x) <= kMaxClientRotationDegrees &&
                   std::abs(value.y) <= kMaxClientRotationDegrees && std::abs(value.z) <= kMaxClientRotationDegrees;
        }

        bool IsPlausibleVelocity(const DirectX::XMFLOAT3& value)
        {
            return IsFiniteVector(value) &&
                   value.x * value.x + value.y * value.y + value.z * value.z <= kMaxClientSpeed * kMaxClientSpeed;
        }
    } // namespace

    std::optional<ClientStateRequest> DecodeClientStateRequest(std::span<const uint8_t> payload)
    {
        if (payload.size() != kClientStateRequestSize)
        {
            return std::nullopt;
        }

        std::size_t offset = 0;
        (void)ReadLeUint32(payload,
                           offset); // Client-chosen network ID: identity comes from the sender, never the wire.
        ClientStateRequest request;
        request.position = ReadLeVector3(payload, offset);
        request.rotation = ReadLeVector3(payload, offset);
        request.velocity = ReadLeVector3(payload, offset);
        const uint16_t propertyCount = ReadLeUint16(payload, offset);
        if (offset != payload.size() || propertyCount != 0)
        {
            return std::nullopt;
        }
        if (!IsPlausibleCoordinate(request.position) || !IsPlausibleRotation(request.rotation) ||
            !IsPlausibleVelocity(request.velocity))
        {
            return std::nullopt;
        }
        return request;
    }
} // namespace MMO

#endif // ENABLE_NETWORKING
