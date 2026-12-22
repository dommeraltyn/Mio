#ifndef GAME_CLIENT_PREDICTION_MIO_TRAVERSAL_H
#define GAME_CLIENT_PREDICTION_MIO_TRAVERSAL_H
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
namespace MioTraversal
{
inline bool Probe(CGameWorld &Source,int Id,CNetObj_PlayerInput Input,vec2 Aim,bool Step)
{
    if(length(Aim)<.001f) return false;
    const vec2 HookAim=normalize(Aim)*1000.f;
    vec2 End[2];
    for(int Variant=0;Variant<2;++Variant)
    {
        CGameWorld World; World.CopyWorldClean(&Source);
        World.m_WorldConfig.m_PredictEvents=false;
        World.m_WorldConfig.m_MioClientPhysics=false; // Evaluate authoritative hook physics.
        World.m_WorldConfig.m_PredictTiles=World.m_WorldConfig.m_PredictFreeze=true;
        World.m_PredictedEvents.clear();
        auto *pChar=World.GetCharacterById(Id);
        if(!pChar) return false;
        vec2 Previous=pChar->Core()->m_Pos;
        for(int Tick=0;Tick<20;++Tick)
        {
            auto In=Input;
            In.m_Hook=Variant && Tick<(Step?14:6);
            if(In.m_Hook) { In.m_TargetX=round_to_int(HookAim.x); In.m_TargetY=round_to_int(HookAim.y); }
            In.m_Fire=(In.m_Fire+(In.m_Fire&1))&INPUT_STATE_MASK;
            pChar->OnDirectInput(&In); ++World.m_GameTick;
            pChar->OnPredictedInput(&In); World.Tick();
            pChar=World.GetCharacterById(Id);
            if(!pChar) return false;
            const vec2 Pos=pChar->Core()->m_Pos;
            if(distance(Previous,Pos)>64.f || FreezePrediction::Frozen(*pChar) ||
                FreezePrediction::Touches(World,Id,Previous,Pos,1.f) ||
                World.Collision()->GetCollisionAt(Pos.x,Pos.y)==TILE_DEATH) return false;
            if(Variant && pChar->Core()->HookedPlayer()>=0) return false;
            Previous=Pos;
        }
        End[Variant]=pChar->Core()->m_Pos;
    }
    if(Step) return End[1].y<End[0].y-4.f && (End[1].x-End[0].x)*Input.m_Direction>=-2.f;
    return End[1].y>End[0].y+2.f && std::abs(End[1].x-End[0].x)<16.f;
}
inline bool Find(CGameWorld &World,int Id,CNetObj_PlayerInput Input,bool Step,int Height,vec2 &Aim)
{
    auto *pChar=World.GetCharacterById(Id);
    if(!pChar || !World.Collision() || Input.m_Hook || Input.m_Jump || (Input.m_Fire&1)) return false;
    const auto *Core=pChar->Core(); const vec2 Pos=Core->m_Pos;
    const float Reach=std::min(float(Core->m_Tuning.m_HookLength),Step?std::clamp(Height,1,4)*32.f+96.f:320.f);
    if(Step)
    {
        if(!Input.m_Direction) return false;
        bool Ledge=false;
        for(float Distance:{32.f,48.f,64.f,80.f})
        {
            const float X=Pos.x+Input.m_Direction*Distance;
            const float Foot=Pos.y+12.f;
            if(!World.Collision()->CheckPoint(vec2(X,Foot))) continue;
            for(int Rise=1;Rise<=std::clamp(Height,1,4)*32+28;++Rise)
            {
                const vec2 Above(X,Foot-Rise);
                if(World.Collision()->CheckPoint(Above)) continue;
                Ledge=true;
                const vec2 Target=Above+vec2(0,2);
                const vec2 Delta=Target-Pos;
                if(length(Delta)<42.f || length(Delta)>Reach || Delta.y>=-4.f) break;
                vec2 Hit;
                if(World.Collision()->IntersectLineTeleHook(Pos,Target,&Hit,nullptr)==TILE_SOLID &&
                    length(Hit-Pos)>=42.f && Probe(World,Id,Input,Hit-Pos,true))
                { Aim=normalize(Hit-Pos)*1000.f; return true; }
                break;
            }
        }
        // A close ledge edge can be inside the core's 46-unit hook dead zone.
        // In that case an upper tile is needed to lift the tee onto the ledge.
        if(Ledge) for(float Degrees:{35.f,50.f,65.f,80.f})
        {
            const float A=Degrees*pi/180.f;
            const vec2 Dir(Input.m_Direction*std::cos(A),-std::sin(A));
            vec2 Hit;
            if(World.Collision()->IntersectLineTeleHook(Pos,Pos+Dir*Reach,&Hit,nullptr)!=TILE_SOLID || length(Hit-Pos)<48.f) continue;
            if(Probe(World,Id,Input,Hit-Pos,true)) { Aim=normalize(Hit-Pos)*1000.f; return true; }
        }
    }
    else for(float Degrees:{90.f,80.f,100.f,70.f})
    {
        const vec2 Dir=direction(Degrees*pi/180.f);
        vec2 Hit;
        if(World.Collision()->IntersectLineTeleHook(Pos,Pos+Dir*Reach,&Hit,nullptr)!=TILE_SOLID || length(Hit-Pos)<42.f) continue;
        if(Probe(World,Id,Input,Hit-Pos,false)) { Aim=normalize(Hit-Pos)*1000.f; return true; }
    }
    return false;
}
struct SStepPlan
{
    vec2 m_Aim=vec2(0,0);
    int m_HookTicks=0;
    float m_LandingY=0;
};
inline bool PlanStep(CGameWorld &Source,int Id,CNetObj_PlayerInput Input,SStepPlan &Plan)
{
    auto *pOriginal=Source.GetCharacterById(Id);
    if(!pOriginal || !pOriginal->IsGrounded() || !Input.m_Direction || Input.m_Hook || Input.m_Jump || (Input.m_Fire&1)) return false;
    const vec2 Start=pOriginal->Core()->m_Pos;
    const float Floor=std::floor((Start.y+15.5f)/32.f)*32.f;
    const float LandingY=Floor-32.f-15.f;
    vec2 Aim;
    if(!Find(Source,Id,Input,true,1,Aim)) return false;
    // Plan the release as well as the launch: a long hook otherwise overshoots
    // the one-tile landing even though it initially clears the ledge.
    for(int Hold=3;Hold<=16;++Hold)
    {
        CGameWorld Probe; Probe.CopyWorldClean(&Source);
        Probe.m_WorldConfig.m_MioClientPhysics=false;
        Probe.m_WorldConfig.m_PredictEvents=false;
        Probe.m_WorldConfig.m_PredictFreeze=Probe.m_WorldConfig.m_PredictTiles=true;
        Probe.m_PredictedEvents.clear();
        bool Safe=true;
        for(int Tick=0;Tick<36;++Tick)
        {
            auto *p=Probe.GetCharacterById(Id);
            if(!p) { Safe=false;break; }
            auto In=Input;
            In.m_Hook=Tick<Hold;
            In.m_TargetX=round_to_int(Aim.x); In.m_TargetY=round_to_int(Aim.y);
            const vec2 Before=p->Core()->m_Pos;
            p->OnDirectInput(&In); ++Probe.m_GameTick;p->OnPredictedInput(&In);Probe.Tick();
            p=Probe.GetCharacterById(Id);
            if(!p || FreezePrediction::Frozen(*p) || p->Core()->HookedPlayer()>=0 ||
                FreezePrediction::Touches(Probe,Id,Before,p->Core()->m_Pos,1.f) ||
                p->Core()->m_Pos.y<LandingY-4.f || distance(Before,p->Core()->m_Pos)>64.f)
            { Safe=false;break; }
            if(Tick>=Hold && p->IsGrounded() && std::abs(p->Core()->m_Pos.y-LandingY)<=1.5f &&
                (p->Core()->m_Pos.x-Start.x)*Input.m_Direction>24.f)
            {
                Plan={Aim,Hold,LandingY};return true;
            }
        }
        (void)Safe;
    }
    return false;
}

}
#endif
