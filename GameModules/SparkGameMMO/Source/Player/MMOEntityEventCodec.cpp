/**
 * @file MMOEntityEventCodec.cpp
 * @brief EntitySpawn / EntityDestroy payload decoders for the MMO client.
 */

#include "MMOEntityEventCodec.h"

#ifdef ENABLE_NETWORKING

#include <cmath>
#include <cstddef>
#include <cstring>

namespace MMO
{
    namespace
    {
        class EntityWireReader
        {
          public:
            explicit EntityWireReader(std::span<const uint8_t> data) : m_data(data) {}

            uint16_t ReadUint16()
            {
                if (m_error || m_pos + 2 > m_data.size())
                {
                    m_error = true;
                    return 0;
                }
                const uint16_t val =
                    static_cast<uint16_t>(m_data[m_pos]) | (static_cast<uint16_t>(m_data[m_pos + 1]) << 8);
                m_pos += 2;
                return val;
            }

            uint32_t ReadUint32()
            {
                if (m_error || m_pos + 4 > m_data.size())
                {
                    m_error = true;
                    return 0;
                }
                uint32_t val = 0;
                for (int i = 0; i < 4; ++i)
                {
                    val |= static_cast<uint32_t>(m_data[m_pos++]) << (i * 8);
                }
                return val;
            }

            float ReadFloat()
            {
                if (m_error)
                {
                    return 0.0f;
                }
                const uint32_t bits = ReadUint32();
                float val = 0.0f;
                std::memcpy(&val, &bits, sizeof(float));
                return val;
            }

            std::string ReadString()
            {
                const uint16_t len = ReadUint16();
                if (m_error)
                {
                    return {};
                }
                if (m_pos + len > m_data.size())
                {
                    m_error = true;
                    return {};
                }
                std::string out(len, '\0');
                for (uint16_t i = 0; i < len; ++i)
                {
                    out[i] = static_cast<char>(m_data[m_pos++]);
                }
                return out;
            }

            DirectX::XMFLOAT3 ReadVector3()
            {
                if (m_error)
                {
                    return {0.0f, 0.0f, 0.0f};
                }
                const float x = ReadFloat();
                const float y = ReadFloat();
                const float z = ReadFloat();
                return {x, y, z};
            }

            bool HasError() const { return m_error; }

          private:
            std::span<const uint8_t> m_data;
            std::size_t m_pos = 0;
            bool m_error = false;
        };
    } // namespace

    std::optional<EntitySpawnEvent> DecodeEntitySpawn(std::span<const uint8_t> payload)
    {
        EntityWireReader reader(payload);
        EntitySpawnEvent event;
        event.networkId = reader.ReadUint32();
        event.clientId = reader.ReadUint32();
        event.entityType = reader.ReadString();
        event.position = reader.ReadVector3();
        (void)reader.ReadVector3(); // Rotation is not shown in the MMO player summary.
        if (reader.HasError())
        {
            return std::nullopt;
        }
        // The position seeds a remote player's current and target position; a NaN or
        // infinity there would poison every interpolation step that follows.
        if (!std::isfinite(event.position.x) || !std::isfinite(event.position.y) || !std::isfinite(event.position.z))
        {
            return std::nullopt;
        }
        return event;
    }

    std::optional<uint32_t> DecodeEntityDestroy(std::span<const uint8_t> payload)
    {
        EntityWireReader reader(payload);
        const uint32_t networkId = reader.ReadUint32();
        if (reader.HasError())
        {
            return std::nullopt;
        }
        return networkId;
    }
} // namespace MMO

#endif // ENABLE_NETWORKING
