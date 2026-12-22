#ifndef GAME_CLIENT_COMPONENTS_MIO_INPUT_HELPERS_H
#define GAME_CLIENT_COMPONENTS_MIO_INPUT_HELPERS_H

#include <base/vmath.h>
#include <algorithm>

struct SMioRehookRetry
{
    int m_Retries = 0;
    bool m_Missed = false, m_Done = false;
    int m_ReleaseTick = -1;

    bool UpdateRetry(bool Miss, bool Idle, int Tick, int Delay, int Limit)
    {
        if(m_Done) return false;
        if(Miss && !m_Missed)
        {
            ++m_Retries;
            m_ReleaseTick = Tick + Delay - 1;
            m_Missed = true;
        }
        if(Idle && Tick > m_ReleaseTick) m_Missed = false;
        if(m_Retries > Limit) m_Done = true;
        return !m_Done;
    }
};
#endif
