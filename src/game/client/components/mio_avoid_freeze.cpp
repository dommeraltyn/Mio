// Input timeline/danger-probe approach adapted from the user-supplied
// Kinetix avoid_freeze example. No UI, globals or foreign component are imported.
#include "mio_avoid_freeze.h"
#include <base/math.h>
#include <base/mem.h>
#include <base/time.h>
#include <engine/shared/config.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
#include <algorithm>
#include <array>
#include <memory>
#include <vector>
namespace MioAvoid
{
namespace
{
constexpr int MAX_ACTIONS=96,BEAM_WIDTH=4,MAX_HORIZON=32;
int Difference(const CNetObj_PlayerInput &A,const CNetObj_PlayerInput &B)
{
    return (A.m_Direction!=B.m_Direction)+(!!A.m_Jump!=!!B.m_Jump)+(!!A.m_Hook!=!!B.m_Hook)+
        (A.m_TargetX!=B.m_TargetX || A.m_TargetY!=B.m_TargetY);
}
void Copy(CGameWorld &To,CGameWorld &From,int Id)
{
    To.CopyWorldClean(&From); To.m_LocalClientId=Id;
    To.m_WorldConfig.m_PredictTiles=true; To.m_WorldConfig.m_PredictFreeze=true;
    To.m_WorldConfig.m_PredictEvents=false; To.m_PredictedEvents.clear();
}
bool Step(CGameWorld &World,int Id,const CNetObj_PlayerInput &Input,const SOptions &O,vec2 &Pos)
{
    auto *Char=World.GetCharacterById(Id);
    if(!Char) return !O.m_Kill;
    const vec2 Before=Char->Core()->m_Pos;
    Char->OnDirectInput(&Input); ++World.m_GameTick;
    Char->OnPredictedInput(&Input); World.Tick();
    Char=World.GetCharacterById(Id);
    if(!Char) return !O.m_Kill;
    Pos=Char->Core()->m_Pos;
    const bool Displaced=distance(Before,Pos)>256.f; // teleports are not a physical sweep across the map
    if(O.m_Freeze && (FreezePrediction::Frozen(*Char) || FreezePrediction::At(World,Id,Pos) ||
        (!Displaced && FreezePrediction::Touches(World,Id,Before,Pos,0.f)))) return false;
    auto *Col=World.Collision();
    const int Steps=Displaced?1:std::clamp(int(distance(Before,Pos)/8.f)+1,1,32);
    for(int n=0;n<=Steps && (O.m_Tele || O.m_Kill);++n) {
        const vec2 P=mix(Before,Pos,float(n)/Steps); const int Index=Col->GetPureMapIndex(P);
        if(O.m_Tele && (Col->IsTeleport(Index) || Col->IsEvilTeleport(Index) || Col->IsCheckTeleport(Index) || Col->IsCheckEvilTeleport(Index))) return false;
        if(O.m_Kill) for(vec2 Corner:{vec2(-9,-9),vec2(9,-9),vec2(-9,9),vec2(9,9)})
            if(Col->GetCollisionAt(P.x+Corner.x,P.y+Corner.y)==TILE_DEATH || Col->GetFrontCollisionAt(P.x+Corner.x,P.y+Corner.y)==TILE_DEATH) return false;
    }
    return true;
}
int Danger(CGameWorld &Root,int Id,const CNetObj_PlayerInput &First,int Delay,const CNetObj_PlayerInput &Rest,int Horizon,const SOptions &O)
{
    CGameWorld Sim; Copy(Sim,Root,Id); vec2 Pos{};
    for(int t=0;t<Horizon;++t) if(!Step(Sim,Id,t<Delay?First:Rest,O,Pos)) return t+1;
    return 0;
}
void Commit(CNetObj_PlayerInput &Out,const CNetObj_PlayerInput &Plan,const SOptions &O)
{
    // Permissions apply in both Strict and Smart, and on every cached/replanned result.
    if(O.m_Direction) Out.m_Direction=Plan.m_Direction;
    if(O.m_Jump) Out.m_Jump=Plan.m_Jump;
    if(O.m_Hook) Out.m_Hook=Plan.m_Hook;
    if(O.m_Aim && O.m_Hook && O.m_HookAssist) { Out.m_TargetX=Plan.m_TargetX; Out.m_TargetY=Plan.m_TargetY; }
}
struct SNode
{
    std::unique_ptr<CGameWorld> m_World;
    CNetObj_PlayerInput m_First{},m_Last{};
    int m_Diff=0;
    float m_Distance=0;
};
bool Better(const SNode &A,const SNode &B)
{
    return A.m_Diff!=B.m_Diff?A.m_Diff<B.m_Diff:A.m_Distance<B.m_Distance;
}
SResult Plan(CGameWorld &Source,int Id,CNetObj_PlayerInput &Input,const SOptions &O)
{
    SResult Result;
    auto *Char=Source.GetCharacterById(Id);
    if(!Char || !Source.Collision() || FreezePrediction::Frozen(*Char)) return Result;
    CGameWorld Root; Copy(Root,Source,Id);
    // Retain nearby collision partners and existing hooked tees. The supplied
    // example removed everyone; doing so here would erase real hook/hammer physics.
    const vec2 Origin=Char->Core()->m_Pos;
    for(int Other=0;Other<MAX_CLIENTS;++Other) if(Other!=Id && Other!=Char->Core()->HookedPlayer())
        if(auto *C=Root.GetCharacterById(Other)) if(distance(C->Core()->m_Pos,Origin)>1600.f) C->Destroy();
    const int Horizon=std::clamp(O.m_Horizon,4,MAX_HORIZON);
    const auto Raw=Input;
    Result.m_DangerTick=Danger(Root,Id,Raw,0,Raw,Horizon,O);
    ++Result.m_Simulations;
    if(!Result.m_DangerTick) return Result; // never release a safe manually held hook
    if(O.m_Hook && Raw.m_Hook) {
        auto Released=Raw; Released.m_Hook=0;
        ++Result.m_Simulations;
        if(!Danger(Root,Id,Released,0,Released,Horizon,O)) {
            ++Result.m_Simulations;
            if(Result.m_DangerTick>O.m_TicksBefore && !Danger(Root,Id,Raw,1,Released,Horizon,O)) return Result;
            Commit(Input,Released,O); Result.m_Changed=true; Result.m_FullPlan=true; Result.m_Depth=Horizon; return Result;
        }
    }
    std::array<CNetObj_PlayerInput,MAX_ACTIONS> Actions;
    int Count=0;
    const auto Add=[&](CNetObj_PlayerInput In) {
        if(Count==MAX_ACTIONS) return;
        for(int n=0;n<Count;++n) if(!mem_comp(&Actions[n],&In,sizeof(In))) return;
        Actions[Count++]=In;
    };
    Add(Raw);
    const int Brake=Char->Core()->m_Vel.x>.5f?-1:Char->Core()->m_Vel.x<-.5f?1:0;
    for(int Dir:{Raw.m_Direction,Brake,0,-1,1}) for(int Jump:{!!Raw.m_Jump,!Raw.m_Jump}) for(int Hook:{!!Raw.m_Hook,!Raw.m_Hook}) {
        auto In=Raw;
        if(O.m_Direction) In.m_Direction=Dir;
        if(O.m_Jump) In.m_Jump=Jump;
        if(O.m_Hook && (!Hook || O.m_HookAssist || Raw.m_Hook)) In.m_Hook=Hook;
        Add(In);
    }
    if(O.m_Aim && O.m_Hook && O.m_HookAssist) {
        const int Angles=std::clamp(O.m_Angles,1,36);
        const float Centre=angle(vec2(float(Raw.m_TargetX),float(Raw.m_TargetY)));
        const float Fov=std::clamp(O.m_Fov,0.f,360.f)*pi/180.f;
        const float Range=std::min(std::max(1.f,O.m_HookRange),float(Char->Core()->m_Tuning.m_HookLength));
        for(int Ray=0;Ray<Angles;++Ray) {
            const float Offset=Angles>1?(float(Ray)/(Angles-1)-.5f)*Fov:0.f;
            const vec2 Dir=direction(Centre+Offset); vec2 Hit;
            const int Tile=Root.Collision()->IntersectLineTeleHook(Origin,Origin+Dir*Range,&Hit,nullptr);
            if(!Tile || Tile==TILE_NOHOOK || Tile==TILE_TELEINHOOK) continue;
            for(int Move:{Raw.m_Direction,Brake,0}) for(int Jump:{!!Raw.m_Jump,!Raw.m_Jump}) {
                auto In=Raw; In.m_Hook=1;
                if(O.m_Direction) In.m_Direction=Move;
                if(O.m_Jump) In.m_Jump=Jump;
                In.m_TargetX=round_to_int(Dir.x*1000); In.m_TargetY=round_to_int(Dir.y*1000);
                Add(In);
            }
        }
    }
    if(Count<=1) return Result;
    std::stable_sort(Actions.begin()+1,Actions.begin()+Count,[&](const auto &A,const auto &B) { return Difference(A,Raw)<Difference(B,Raw); });
    // Constant safe actions provide a fully verified fallback if the bounded
    // timeline search cannot finish. A partial plan is never called safe.
    const int64_t Started=time_get_impl(), Budget=time_freq()*3/1000;
    CNetObj_PlayerInput Fallback=Raw;
    bool HasFallback=false;
    for(int n=1;n<Count;++n) {
        if(n>3 && time_get_impl()-Started>Budget/2) break;
        ++Result.m_Simulations;
        if(!Danger(Root,Id,Actions[n],0,Actions[n],Horizon,O)) { Fallback=Actions[n]; HasFallback=true; break; }
    }
    // A constant action that survived the entire horizon already provides a
    // verified result. Avoid copying worlds for a second timeline search.
    if(!HasFallback) {
        // Same idea as the supplied beam planner: every predicted tick gets its
        // own input, ranked by input changes first, reference-trajectory distance second.
        CGameWorld Reference; Copy(Reference,Root,Id);
        vec2 RefPos[MAX_HORIZON]; vec2 Ref=Origin;
        for(int t=0;t<Horizon;++t) { Step(Reference,Id,Raw,O,Ref); RefPos[t]=Ref; }
        std::vector<SNode> Beam;
        SNode First; First.m_World=std::make_unique<CGameWorld>(); Copy(*First.m_World,Root,Id); First.m_Last=Raw; Beam.push_back(std::move(First));
        for(int Depth=0;Depth<Horizon;++Depth) {
            std::vector<SNode> Next; Next.reserve(BEAM_WIDTH);
            bool TimedOut=false;
            for(const auto &Parent:Beam) for(int n=0;n<Count;++n) {
                if(time_get_impl()-Started>Budget) { TimedOut=true; break; }
                CGameWorld Sim; Copy(Sim,*Parent.m_World,Id); vec2 Pos=Origin;
                ++Result.m_Simulations;
                if(!Step(Sim,Id,Actions[n],O,Pos)) continue;
                SNode Child;
                Child.m_First=Depth?Parent.m_First:Actions[n]; Child.m_Last=Actions[n];
                Child.m_Diff=Parent.m_Diff+Difference(Parent.m_Last,Actions[n]);
                Child.m_Distance=Parent.m_Distance+distance(Pos,RefPos[Depth]);
                if(int(Next.size())==BEAM_WIDTH && !Better(Child,Next.back())) continue;
                Child.m_World=std::make_unique<CGameWorld>(); Copy(*Child.m_World,Sim,Id);
                Next.push_back(std::move(Child)); std::stable_sort(Next.begin(),Next.end(),Better);
                if(int(Next.size())>BEAM_WIDTH) Next.pop_back();
            }
            if(TimedOut || Next.empty()) break;
            Beam=std::move(Next); Result.m_Depth=Depth+1;
        }
        if(Result.m_Depth==Horizon && !Beam.empty()) { Fallback=Beam.front().m_First; HasFallback=true; Result.m_FullPlan=true; }
    }
    if(HasFallback) {
        // React earlier in Strict while retaining the minimal-input preference of Smart.
        if(Result.m_DangerTick>O.m_TicksBefore && Difference(Fallback,Raw) &&
            !Danger(Root,Id,Raw,1,Fallback,Horizon,O)) return Result;
        Commit(Input,Fallback,O); Result.m_Changed=Difference(Input,Raw)!=0;
        Result.m_FullPlan=true;
    }
    return Result;
}
}
SOptions FromConfig(const CConfig &Config)
{
    SOptions O;
    O.m_Enabled=false; // Mio: old avoid replaced by the ported Null avoid
    O.m_Freeze=Config.m_ClZzAvoidFreeze; O.m_Kill=Config.m_ClZzAvoidKill; O.m_Tele=Config.m_ClZzAvoidTele;
    O.m_Direction=Config.m_ClZzAvoidDir; O.m_Jump=Config.m_ClZzAvoidJumpOverride;
    O.m_Hook=Config.m_ClZzAvoidHook; O.m_Aim=Config.m_ClZzAvoidAim; O.m_HookAssist=Config.m_ClZzAvoidHookAssist;
    O.m_Horizon=std::clamp(Config.m_ClZzAvoidLookahead,4,32);
    O.m_TicksBefore=Config.m_ClZzAvoidMode==0?4:2;
    O.m_Angles=Config.m_ClZzAvoidAimAngles; O.m_Fov=float(Config.m_ClZzAvoidAimFov);
    return O;
}
void CPlanner::Reset() { m_LastTick=-1; m_LastId=-1; m_LastResult={}; }
SResult CPlanner::Apply(CGameWorld &World,int Id,int Tick,CNetObj_PlayerInput &Input,const SOptions &O)
{
    if(!O.m_Enabled || !(O.m_Freeze || O.m_Kill || O.m_Tele) || !(O.m_Direction || O.m_Jump || O.m_Hook)) { Reset(); return {}; }
    if(Tick==m_LastTick && Id==m_LastId && O==m_LastOptions && !mem_comp(&Input,&m_LastInput,sizeof(Input))) {
        Commit(Input,m_LastOutput,O); return m_LastResult;
    }
    m_LastTick=Tick; m_LastId=Id; m_LastOptions=O; m_LastInput=Input;
    m_LastResult=Plan(World,Id,Input,O); m_LastOutput=Input;
    return m_LastResult;
}
}
