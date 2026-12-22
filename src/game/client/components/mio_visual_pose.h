#ifndef GAME_CLIENT_COMPONENTS_MIO_VISUAL_POSE_H
#define GAME_CLIENT_COMPONENTS_MIO_VISUAL_POSE_H
#include <game/client/animstate.h>
#include <game/client/render.h>
#include <array>
#include <cmath>
struct SMioVisualPose {
    bool m_Valid = false, m_WeaponValid = false, m_HookActive = false;
    CAnimState m_State = *CAnimState::GetIdle();
    CTeeRenderInfo m_Info;
    std::shared_ptr<CManagedTeeRenderInfo> m_pSkin;
    vec2 m_Pos = vec2(0, 0), m_Dir = vec2(1, 0), m_HookPos = vec2(0, 0), m_WeaponPos = vec2(0, 0);
    float m_CapturedAt = -100.f, m_WeaponCapturedAt = -100.f;
    float m_WeaponRotation = 0;
    int m_Weapon = 0, m_WeaponQuad = 0, m_Emote = 0;
};
namespace MioHeaven
{
inline bool Finite(vec2 P) { return std::isfinite(P.x) && std::isfinite(P.y); }
inline SMioVisualPose Freeze(const SMioVisualPose &Source,vec2 Anchor,float Now,const CTeeRenderInfo &Fallback,vec2 Dir,float HookLength)
{
    const bool Fresh=Source.m_Valid && Now>=Source.m_CapturedAt && Now-Source.m_CapturedAt<=.25f &&
        Finite(Source.m_Pos) && distance(Source.m_Pos,Anchor)<=128.f;
    SMioVisualPose Pose=Fresh?Source:SMioVisualPose{};
    if(!Fresh) { Pose.m_Valid=true; Pose.m_Info=Fallback; Pose.m_Info.m_Size=64; Pose.m_Dir=Finite(Dir)?Dir:vec2(1,0); }
    const vec2 Delta=Anchor-Pose.m_Pos;
    Pose.m_Pos=Anchor;
    if(Pose.m_WeaponValid)
    {
        Pose.m_WeaponValid=Pose.m_WeaponCapturedAt==Pose.m_CapturedAt && Finite(Pose.m_WeaponPos) &&
            distance(Pose.m_WeaponPos,Source.m_Pos)<=128.f && Pose.m_Weapon>=0 && Pose.m_Weapon<NUM_WEAPONS;
        if(Pose.m_WeaponValid) Pose.m_WeaponPos+=Delta;
    }
    if(Pose.m_HookActive)
    {
        Pose.m_HookActive=Finite(Pose.m_HookPos) && distance(Pose.m_HookPos,Source.m_Pos)<=std::max(64.f,HookLength)+64.f;
        if(Pose.m_HookActive) Pose.m_HookPos+=Delta;
    }
    return Pose;
}
struct CHitGate
{
    std::array<int,MAX_CLIENTS> m_Last;
    CHitGate() { Reset(); }
    void Reset() { m_Last.fill(-1); }
    bool Claim(int Id,int Tick)
    {
        if(Id<0 || Id>=MAX_CLIENTS || m_Last[Id]==Tick) return false;
        m_Last[Id]=Tick; return true;
    }
};
}
#endif
