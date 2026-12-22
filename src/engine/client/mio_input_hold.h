#ifndef ENGINE_CLIENT_MIO_INPUT_HOLD_H
#define ENGINE_CLIENT_MIO_INPUT_HOLD_H
#include <generated/protocol.h>
#include <algorithm>
#include <cstdint>

// The prediction ring keeps fresh controls. Only the wire copy is held.
class CMioInputHold
{
    CNetObj_PlayerInput m_Wire{};
    int64_t m_Last=0;
    int m_Delay=-1;
    bool m_Valid=false, m_Enabled=false;
public:
    void Reset() { *this={}; }
    const CNetObj_PlayerInput &Last() const { return m_Wire; }
    const CNetObj_PlayerInput &Select(const CNetObj_PlayerInput &Input,int64_t Now,int64_t Frequency,bool Enabled,int Delay)
    {
        Enabled=Enabled && !(Input.m_PlayerFlags&(PLAYERFLAG_CHATTING|PLAYERFLAG_IN_MENU));
        Delay=std::clamp(Delay,20,400);
        if(!Enabled || !m_Valid || !m_Enabled || m_Delay!=Delay || Now<m_Last ||
            Now-m_Last>=int64_t(Delay)*Frequency/1000)
        {
            m_Wire=Input;
            m_Last=Now;
        }
        m_Valid=true; m_Enabled=Enabled; m_Delay=Delay;
        return m_Wire;
    }
};
#endif
