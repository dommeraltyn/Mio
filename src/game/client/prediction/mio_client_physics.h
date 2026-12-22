#ifndef GAME_CLIENT_PREDICTION_MIO_CLIENT_PHYSICS_H
#define GAME_CLIENT_PREDICTION_MIO_CLIENT_PHYSICS_H
#include <game/collision.h>
#include <game/gamecore.h>
namespace MioClientPhysics
{
struct SOptions
{
    float m_TimeScale=1.f, m_SprintScale=1.25f, m_FallScale=5.f;
    bool m_Sprint=false, m_FastFall=false;
    int m_StepTiles=0;
};
inline void Prepare(CCharacterCore &Core, CCollision &Collision, bool Grounded, const SOptions &O)
{
    const int Dir=Core.m_Input.m_Direction;
    if(O.m_Sprint && Grounded && Dir && Core.m_Vel.x*Dir>=0.f)
    {
        const float Limit=float(Core.m_Tuning.m_GroundControlSpeed)*std::clamp(O.m_SprintScale,1.f,2.f);
        if(std::abs(Core.m_Vel.x)<Limit)
            Core.m_Vel.x=Dir*std::min(Limit,std::abs(Core.m_Vel.x)+float(Core.m_Tuning.m_GroundControlAccel)*.4f);
    }
    if(O.m_FastFall && !Grounded && Core.m_Vel.y>=0.f && Core.m_Vel.y<48.f)
        Core.m_Vel.y=std::min(48.f,Core.m_Vel.y+std::max(.5f,std::abs(float(Core.m_Tuning.m_Gravity)))*(std::clamp(O.m_FallScale,1.f,10.f)-1.f));
    if(O.m_StepTiles<=0 || !Grounded || !Dir || Core.m_Input.m_Jump || Core.m_Vel.x*Dir<=0.f) return;
    const vec2 Size(CCharacterCore::PhysicalSize(),CCharacterCore::PhysicalSize());
    const vec2 Ahead(Core.m_Vel.x*std::clamp(O.m_TimeScale,.25f,3.f)+Dir*.5f,0.f);
    if(!Collision.TestBox(Core.m_Pos+Ahead,Size)) return;
    // Client prediction deliberately steps the body, without jumping or requiring a hook anchor.
    // A ceiling still blocks the rise. Authoritative snapshots can undo this local displacement.
    for(int Rise=1;Rise<=std::clamp(O.m_StepTiles,1,4)*32+1;++Rise)
    {
        const vec2 Up=Core.m_Pos-vec2(0,float(Rise));
        if(Collision.TestBox(Up,Size)) break;
        if(!Collision.TestBox(Up+Ahead,Size))
        {
            Core.m_Pos=Up;
            if(Core.m_HookState==HOOK_IDLE) Core.m_HookPos=Up;
            return;
        }
    }
}
inline void Move(CCharacterCore &Core,float TimeScale)
{
    const float Scale=std::clamp(TimeScale,.25f,3.f);
    Core.m_Vel*=Scale;
    Core.Move();
    Core.m_Vel/=Scale; // No exponential velocity accumulation on subsequent ticks.
}
}
#endif
