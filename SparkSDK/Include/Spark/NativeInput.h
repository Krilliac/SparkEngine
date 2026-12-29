/**
 * @file NativeInput.h
 * @brief Borrowed game-thread view of the host input device. Frame queries
 * read the host's latched snapshot without advancing the input sequence.
 */
#pragma once
#include <utility>

class InputManager;

namespace Spark
{
    class NativeInput
    {
      public:
        explicit NativeInput(::InputManager& input) : m_input(input) {}
        bool IsKeyDown(int key) const;
        bool IsFrameKeyDown(int key) const;
        bool WasKeyPressed(int key) const;
        bool WasKeyReleased(int key) const;
        unsigned long long GetInputFrameSequence() const noexcept;
        bool IsMouseButtonDown(int button) const;
        bool IsMouseCaptured() const;
        std::pair<int, int> GetMouseDelta() const;
        /// Deliver an in-process key transition through the host message path.
        void SetKeyHeld(int key, bool held) const;

        void CaptureMouse(bool capture) const;
        bool WasMouseButtonPressed(int button) const;
        bool WasMouseButtonReleased(int button) const;

      private:
        ::InputManager& m_input;
    };
} // namespace Spark
