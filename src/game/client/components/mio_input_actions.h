#ifndef GAME_CLIENT_COMPONENTS_MIO_INPUT_ACTIONS_H
#define GAME_CLIENT_COMPONENTS_MIO_INPUT_ACTIONS_H
namespace MioInputActions
{
struct CMultiCombat
{
    int m_Ranged=-1, m_Weapon=0, m_LastTick=-1, m_Fire=0, m_Attack=-1, m_SentTick=-1;
    bool m_Active=false, m_Waiting=false;
    bool Update(bool Ready,int Tick,int PreviousFire,int ActiveWeapon,int AttackTick,int Reload,int Ranged,bool HaveHammer,bool HaveRanged,int &Wanted,int &Fire)
    {
        if(!Ready || !HaveHammer || !HaveRanged) { *this={}; return false; }
        if(!m_Active || Tick<m_LastTick) { *this={}; m_Active=true; m_Ranged=Ranged; m_Fire=PreviousFire; m_Weapon=0; }
        if(m_LastTick!=Tick)
        {
            m_LastTick=Tick;
            m_Fire=(m_Fire+(m_Fire&1))&63;
            if(m_Waiting && AttackTick!=m_Attack)
            { m_Waiting=false; m_Weapon=m_Weapon==0?m_Ranged:0; }
            // A missing acknowledgement must not lock the module across reconnects.
            if(m_Waiting && Tick-m_SentTick>100) m_Waiting=false;
            if(!m_Waiting && ActiveWeapon==m_Weapon && Reload==0)
            { m_Fire=(m_Fire+1)&63; m_Waiting=true; m_Attack=AttackTick; m_SentTick=Tick; }
        }
        Wanted=m_Weapon+1; Fire=m_Fire;
        return true;
    }
};

struct CFlyActivation
{
    bool m_Down=false,m_Active=false;
    int m_Mode=-1,m_Key=-1;
    bool Update(bool Enabled,bool Ready,bool Typing,bool Down,int Mode,int Key,bool BackgroundChat=false)
    {
        if(Mode!=m_Mode || Key!=m_Key) { m_Active=false; m_Down=false; m_Mode=Mode; m_Key=Key; }
        if(!Enabled || !Ready) { m_Active=false; m_Down=Down; return false; }
        if(Typing) {
            m_Down=Down;
            if(BackgroundChat) return Mode==1?m_Active:Down;
            m_Active=false; return false;
        }
        if(Mode==1 && Down && !m_Down) m_Active=!m_Active;
        m_Down=Down;
        return Mode==1?m_Active:Down;
    }
};
inline bool QueueHammerPress(int &Fire,int Previous,int Tick,int &LastTick,bool Ready)
{
    if(!Ready || !(Fire&1)) { LastTick=-1; return false; }
    if(Fire!=Previous) { LastTick=Tick; return false; }
    if(Tick==LastTick) return false;
    Fire=(Fire+2)&63;
    LastTick=Tick;
    return true;
}

// Touch fly activation: the on-screen Fly button drives the same activation
// path as the desktop key. The +mio_fly console command (bound to the touch
// button) holds this flag while the finger is down; CGameClient checks it
// before the real keyboard state, so hold and toggle key modes both work.
inline bool &TouchFlyDown()
{
    static bool s_Down = false;
    return s_Down;
}
}
#endif
