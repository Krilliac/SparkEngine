#pragma once

#include <cstdint>
#include <utility>
#include <vector>

namespace Spark::RHI::OpenGL
{
    /// Single-writer, CPU-only storage. Closing allows repeated replay until the next Begin or Reset.
    template <typename Packet> class GLCommandStream
    {
      public:
        void Begin()
        {
            Reset();
            m_state = State::Recording;
        }

        void Close()
        {
            if (IsRecording())
            {
                m_state = State::Closed;
            }
        }

        void Reset()
        {
            m_state = State::Idle;
            m_packets.clear(); // Destroy every lease and owned payload, retain only empty packet storage.
        }

        bool IsRecording() const { return m_state == State::Recording; }
        bool IsClosed() const { return m_state == State::Closed; }
        const std::vector<Packet>& Packets() const { return m_packets; }

        void Record(Packet&& packet)
        {
            if (IsRecording())
            {
                m_packets.push_back(std::move(packet));
            }
        }

      private:
        enum class State : int
        {
            Idle,
            Recording,
            Closed
        };

        State m_state = State::Idle;
        std::vector<Packet> m_packets;
    };
} // namespace Spark::RHI::OpenGL
