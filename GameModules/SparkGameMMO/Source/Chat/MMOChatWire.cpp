/**
 * @file MMOChatWire.cpp
 * @brief MMO chat wire codec and server relay policy (MMOChatSystem statics).
 *
 * Split from MMOChatSystem.cpp so these functions -- the ones HandleNetworkChat
 * runs on every client chat datagram -- link without NetworkManager, the
 * console or the rest of the chat system. The SEC-120 fuzz target
 * (FuzzerTests/FuzzMMOChatWire.cpp) compiles this file with only the NetBuffer
 * reader. Thread affinity: none (pure functions).
 */

#include "MMOChatSystem.h"

#ifdef ENABLE_NETWORKING
#include <Spark/NetworkClientId.h>
#include <algorithm>
#include <cstddef>
#endif

namespace MMO
{
    bool MMOChatSystem::IsChatTextValid(std::string_view text)
    {
        if (text.empty())
        {
            return false;
        }

        // Decode scalar values so a continuation byte in ordinary UTF-8 never looks like a C1 control.
        for (size_t i = 0; i < text.size();)
        {
            const auto lead = static_cast<uint8_t>(text[i++]);
            uint32_t code = lead;
            if (lead >= 0x80)
            {
                if (lead < 0xC2 || lead > 0xF4)
                {
                    return false;
                }
                const unsigned extra = lead < 0xE0 ? 1 : lead < 0xF0 ? 2 : 3;
                if (text.size() - i < extra)
                {
                    return false;
                }
                code = lead & (0x3Fu >> extra);
                for (unsigned n = 0; n < extra; ++n)
                {
                    const auto next = static_cast<uint8_t>(text[i++]);
                    if ((next & 0xC0) != 0x80)
                    {
                        return false;
                    }
                    code = (code << 6) | (next & 0x3F);
                }
                if ((extra == 2 && code < 0x800) || (extra == 3 && code < 0x10000) ||
                    (code >= 0xD800 && code <= 0xDFFF) || code > 0x10FFFF)
                {
                    return false;
                }
            }

            // Keep horizontal tabs, but reject line separators, directional marks, overrides and isolates.
            if ((code < 0x20 && code != '\t') || (code >= 0x7F && code <= 0x9F) || code == 0x61C || code == 0x200E ||
                code == 0x200F || (code >= 0x2028 && code <= 0x202E) || (code >= 0x2066 && code <= 0x2069))
            {
                return false;
            }
        }
        return true;
    }

#ifdef ENABLE_NETWORKING
    namespace
    {
        class ChatWireReader
        {
          public:
            explicit ChatWireReader(const std::vector<uint8_t>& data) : m_data(data) {}

            uint8_t ReadUint8()
            {
                if (m_error || m_pos >= m_data.size())
                {
                    m_error = true;
                    return 0;
                }
                return m_data[m_pos++];
            }

            uint16_t ReadUint16()
            {
                if (m_error || m_pos + 2 > m_data.size())
                {
                    m_error = true;
                    return 0;
                }
                const uint16_t value =
                    static_cast<uint16_t>(m_data[m_pos]) | (static_cast<uint16_t>(m_data[m_pos + 1]) << 8);
                m_pos += 2;
                return value;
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

            bool HasError() const { return m_error; }

          private:
            const std::vector<uint8_t>& m_data;
            std::size_t m_pos = 0;
            bool m_error = false;
        };

        void WriteChatWireString(std::vector<uint8_t>& out, const std::string& value)
        {
            const uint16_t len = static_cast<uint16_t>((std::min)(value.size(), static_cast<std::size_t>(UINT16_MAX)));
            out.push_back(static_cast<uint8_t>(len & 0xFFu));
            out.push_back(static_cast<uint8_t>((len >> 8) & 0xFFu));
            for (uint16_t i = 0; i < len; ++i)
            {
                out.push_back(static_cast<uint8_t>(value[i]));
            }
        }
    } // namespace

    std::optional<MMOChatSystem::WirePayload> MMOChatSystem::DecodeWirePayload(const std::vector<uint8_t>& payload)
    {
        if (payload.size() < 2)
        {
            return std::nullopt;
        }

        ChatWireReader reader(payload);
        const uint8_t channelValue = reader.ReadUint8();
        WirePayload decoded;
        decoded.senderName = reader.ReadString();
        decoded.text = reader.ReadString();
        if (reader.HasError() || channelValue > static_cast<uint8_t>(ChatChannel::Whisper) ||
            !IsChatTextValid(decoded.senderName) || !IsChatTextValid(decoded.text))
        {
            return std::nullopt;
        }
        decoded.channel = static_cast<ChatChannel>(channelValue);
        return decoded;
    }

    std::vector<uint8_t> MMOChatSystem::EncodeWirePayload(ChatChannel channel, const std::string& senderName,
                                                          const std::string& text)
    {
        std::vector<uint8_t> out;
        out.reserve(1 + 2 + senderName.size() + 2 + text.size());
        out.push_back(static_cast<uint8_t>(channel));
        WriteChatWireString(out, senderName);
        WriteChatWireString(out, text);
        return out;
    }

    std::string MMOChatSystem::ServerAttributedSenderName(std::string_view connectionName, uint32_t clientId)
    {
        // Printable ASCII only: no control characters (log/UI injection), no bytes >= 0x80 (bidi overrides
        // and look-alike glyphs), and no '#', which is reserved for the id suffix appended below.
        std::string display;
        display.reserve(MAX_SENDER_DISPLAY_NAME);
        for (const char c : connectionName)
        {
            if (display.size() >= MAX_SENDER_DISPLAY_NAME)
            {
                break;
            }
            const auto byte = static_cast<unsigned char>(c);
            if (byte >= 0x20 && byte < 0x7F && c != '#')
            {
                display.push_back(c);
            }
        }
        if (display.find_first_not_of(' ') == std::string::npos)
        {
            display = "Player";
        }
        return display + "#" + std::to_string(clientId);
    }

    std::optional<std::vector<uint8_t>> MMOChatSystem::BuildServerRelayPayload(
        const std::vector<uint8_t>& clientPayload, std::string_view connectionName, uint32_t senderClientId)
    {
        if (senderClientId == Spark::Net::INVALID_CLIENT)
        {
            return std::nullopt;
        }
        const std::optional<WirePayload> decoded = DecodeWirePayload(clientPayload);
        if (!decoded || !IsNetworkRoutableChannel(decoded->channel))
        {
            return std::nullopt;
        }
        return EncodeWirePayload(decoded->channel, ServerAttributedSenderName(connectionName, senderClientId),
                                 decoded->text);
    }
#endif // ENABLE_NETWORKING
} // namespace MMO
