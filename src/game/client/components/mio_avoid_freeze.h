#ifndef GAME_CLIENT_COMPONENTS_MIO_AVOID_FREEZE_H
#define GAME_CLIENT_COMPONENTS_MIO_AVOID_FREEZE_H
#include <generated/protocol.h>
class CGameWorld;
class CConfig;
namespace MioAvoid
{
inline bool NeedsPacket(const CNetObj_PlayerInput &Raw,const CNetObj_PlayerInput *pLastSent,bool Enabled)
{
    return Enabled || (pLastSent && (Raw.m_Direction!=pLastSent->m_Direction || Raw.m_Jump!=pLastSent->m_Jump || Raw.m_Hook!=pLastSent->m_Hook));
}
struct SOptions
{
    bool m_Enabled=false, m_Freeze=true, m_Kill=false, m_Tele=false;
    bool m_Direction=true, m_Jump=true, m_Hook=true, m_Aim=false, m_HookAssist=true;
    int m_Horizon=20, m_TicksBefore=3, m_Angles=12;
    float m_Fov=180.f, m_HookRange=380.f;
    bool operator==(const SOptions &) const = default;
};
SOptions FromConfig(const CConfig &Config);
struct SResult
{
    bool m_Changed=false, m_FullPlan=false;
    int m_DangerTick=0, m_Depth=0, m_Simulations=0;
};
class CPlanner
{
    int m_LastTick=-1,m_LastId=-1;
    SOptions m_LastOptions{};
    CNetObj_PlayerInput m_LastInput{},m_LastOutput{};
    SResult m_LastResult{};
public:
    void Reset();
    SResult Apply(CGameWorld &World,int Id,int Tick,CNetObj_PlayerInput &Input,const SOptions &Options);
};
}
#endif
