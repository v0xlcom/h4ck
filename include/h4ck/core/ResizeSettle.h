#pragma once

#include <array>

namespace h4ck
{

// Skips the sizes in between while a window is dragged, so GPU images and X windows are resized once.
// This is the algorithm of USD Composer's viewport (omni.kit.widget.viewport, resize_future), with its
// default frame counts: wait for the mouse button to go up or the mouse to rest, and a few frames more.
//
// One thing is added. While the window manager drags the border of the app window it holds the mouse,
// and Kit sees no button. So the size itself has to rest as well.
class ResizeSettle
{
public:
    using Target = std::array<int, 4>;

    static constexpr int kSettleFrames = 3; // textureFrameDelay
    static constexpr int kPausedFrames = 10; // waitForMousePaused

    // Call every frame while the wanted size differs from the applied one. True means: apply it now.
    // Further calls in the same frame are ignored.
    bool step(int frame, const Target& target, bool buttonDown, int mouseX, int mouseY)
    {
        if (!m_waiting)
        {
            m_waiting = true;
            m_frame = frame;
            m_target = target;
            m_sizeStill = 0;
            m_mouseStill = 0;
            m_sawButton = buttonDown;
            m_mouseX = mouseX;
            m_mouseY = mouseY;
            return false;
        }
        if (frame == m_frame)
        {
            return false;
        }
        m_frame = frame;
        m_sizeStill = target == m_target ? m_sizeStill + 1 : 0;
        m_mouseStill = mouseX == m_mouseX && mouseY == m_mouseY ? m_mouseStill + 1 : 0;
        m_target = target;
        m_mouseX = mouseX;
        m_mouseY = mouseY;
        m_sawButton = m_sawButton || buttonDown;
        bool ready = false;
        if (buttonDown)
        {
            ready = m_mouseStill >= kPausedFrames && m_sizeStill >= kSettleFrames;
        }
        else
        {
            ready = m_sizeStill >= (m_sawButton ? kSettleFrames : kPausedFrames);
        }
        if (ready)
        {
            m_waiting = false;
        }
        return ready;
    }

    // The wanted size is the applied one again.
    void reset()
    {
        m_waiting = false;
    }

private:
    bool m_waiting = false;
    bool m_sawButton = false;
    int m_frame = 0;
    int m_sizeStill = 0;
    int m_mouseStill = 0;
    int m_mouseX = 0;
    int m_mouseY = 0;
    Target m_target{};
};

} // namespace h4ck
