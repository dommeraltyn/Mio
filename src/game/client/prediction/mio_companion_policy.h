#ifndef GAME_CLIENT_PREDICTION_MIO_COMPANION_POLICY_H
#define GAME_CLIENT_PREDICTION_MIO_COMPANION_POLICY_H
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>

namespace MioCompanion
{
inline void FilterOwnerHook(CGameWorld &World,int Dummy,int Owner,CNetObj_PlayerInput &Input,bool FollowHook,bool Rescuing)
{
    if(FollowHook || Rescuing || !Input.m_Hook) return;
    auto *D=World.GetCharacterById(Dummy);
    const auto *O=World.GetCharacterById(Owner);
    if(!D || !O) { Input.m_Hook=0; return; }
    const auto *Core=D->Core();
    if(Core->HookedPlayer()==Owner) { Input.m_Hook=0; return; }
    if(Core->m_HookHitDisabled || !Core->m_Tuning.m_PlayerHooking || !D->CanCollide(Owner)) return;
    if(Core->m_HookState==HOOK_GRABBED) return; // Keep a terrain anchor.
    vec2 Aim=Core->m_HookState==HOOK_FLYING?Core->m_HookDir:vec2(Input.m_TargetX,Input.m_TargetY);
    if(length(Aim)<.001f) return;
    const vec2 Start=Core->m_HookState==HOOK_FLYING?Core->m_HookPos:Core->m_Pos;
    vec2 End=Start+normalize(Aim)*float(Core->m_Tuning.m_HookLength),Hit;
    if(World.Collision()->IntersectLineTeleHook(Start,End,&Hit,nullptr)) End=Hit;
    vec2 Closest;
    if(closest_point_on_line(Start,End,O->Core()->m_Pos,Closest) &&
        distance(Closest,O->Core()->m_Pos)<CCharacterCore::PhysicalSize()+2.f)
        Input.m_Hook=0;
}
}
#endif
