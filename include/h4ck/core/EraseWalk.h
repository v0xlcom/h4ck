#pragma once

#include <chrono>
#include <cstdlib>

namespace h4ck
{

// Erases marked text with the keys a user would press: arrows to its start, arrows to its end, then Backspace.
// Each step waits until the cursor is seen there, and the arrows from start to end give the number of characters.
// If the cursor stops or goes elsewhere, nothing is erased.
class EraseWalk
{
public:
    using Clock = std::chrono::steady_clock;

    enum class Act
    {
        eWait,
        eMove, // Arrow keys: to the left when count is negative.
        eErase, // Backspace, count times. The walk is over.
        eStop // Nothing was erased. The walk is over.
    };

    struct Step
    {
        Act act = Act::eWait;
        int count = 0;
    };

    // Instead of step() while the cursor is not in the input. Programs put it elsewhere for a moment while they draw.
    // True means: give up, nothing was erased.
    bool lost(Clock::time_point now)
    {
        if (!m_lost)
        {
            m_lost = true;
            m_lostAt = now;
        }
        return now - m_lostAt > std::chrono::milliseconds(500);
    }

    // cursor is any number that changes with the cursor's place. toStart and toEnd are from IHarness::inputMark.
    Step step(Clock::time_point now, int cursor, int toStart, int toEnd)
    {
        m_lost = false;
        if (!m_begun || cursor != m_cursor)
        {
            m_moved = m_begun;
            m_begun = true;
            m_cursor = cursor;
            m_changedAt = now;
        }
        const int left = m_atStart ? toEnd : toStart;
        if (m_sent != 0)
        {
            const auto quiet = now - m_changedAt;
            if (!m_moved)
            {
                return now - m_sentAt > std::chrono::milliseconds(500) ? Step{ Act::eStop, 0 } : Step{};
            }
            // More keys can still be on their way, except after a single one.
            if (quiet < std::chrono::milliseconds(std::abs(m_sent) == 1 && left != 0 ? 0 : 100))
            {
                return {};
            }
            m_sent = 0;
        }
        if (left == 0 && m_atStart)
        {
            return m_count > 0 ? Step{ Act::eErase, m_count } : Step{ Act::eStop, 0 };
        }
        if (left == 0)
        {
            m_atStart = true;
            return {};
        }
        if (m_atStart)
        {
            // Past the end, an arrow key may have had no effect, so the count is not certain.
            if (left < 0)
            {
                return { Act::eStop, 0 };
            }
            m_count += left;
        }
        m_sent = left;
        m_sentAt = now;
        m_moved = false;
        return { Act::eMove, left };
    }

private:
    bool m_begun = false;
    bool m_moved = false;
    bool m_atStart = false;
    bool m_lost = false;
    int m_cursor = 0;
    int m_sent = 0;
    int m_count = 0;
    Clock::time_point m_changedAt{};
    Clock::time_point m_sentAt{};
    Clock::time_point m_lostAt{};
};

} // namespace h4ck
