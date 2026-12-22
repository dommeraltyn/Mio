#ifndef GAME_CLIENT_PREDICTION_MIO_WEAPON_ASSISTS_H
#define GAME_CLIENT_PREDICTION_MIO_WEAPON_ASSISTS_H
#include <game/client/prediction/freeze_utils.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/mio_aim_fov.h>
#include <base/time.h>
#include <array>
#include <optional>
namespace MioWeaponAssists
{
inline vec2 Quantize(vec2 Dir)
{
    const vec2 Q(round_to_int(Dir.x*1000.f),round_to_int(Dir.y*1000.f));
    return length(Q)>.001f?normalize(Q):vec2(1,0);
}
inline void Copy(CGameWorld &To,CGameWorld &From,int Id)
{
    To.CopyWorldClean(&From); To.m_LocalClientId=Id;
    To.m_WorldConfig.m_PredictEvents=false; To.m_WorldConfig.m_PredictWeapons=true;
    To.m_WorldConfig.m_PredictTiles=To.m_WorldConfig.m_PredictFreeze=true;
    To.m_PredictedEvents.clear();
}
inline bool Step(CGameWorld &World,int Id,CNetObj_PlayerInput Input)
{
    auto *Char=World.GetCharacterById(Id); if(!Char) return false;
    Input.m_Fire=(Input.m_Fire+(Input.m_Fire&1))&INPUT_STATE_MASK;
    Char->OnDirectInput(&Input); ++World.m_GameTick; Char->OnPredictedInput(&Input); World.Tick();
    return World.GetCharacterById(Id)!=nullptr;
}
inline bool LaserRescue(CGameWorld &Source,int Shooter,int Target,CNetObj_PlayerInput Input,vec2 Aim)
{
    auto *D=Source.GetCharacterById(Shooter); auto *O=Source.GetCharacterById(Target);
    if(!D || !O || !D->CanCollide(Target) || D->LaserHitDisabled() || !FreezePrediction::Frozen(*O) ||
        O->Core()->m_DeepFrozen || O->Core()->m_LiveFrozen || FreezePrediction::At(Source,Target,O->Core()->m_Pos)) return false;
    CGameWorld Shot,Base; Copy(Shot,Source,Shooter); Copy(Base,Source,Shooter);
    auto *Owner=Shot.GetCharacterById(Shooter);
    new CLaser(&Shot,Owner->Core()->m_Pos,Quantize(Aim),Owner->Core()->m_Tuning.m_LaserReach,Shooter,WEAPON_LASER);
    for(int Tick=0;Tick<32;++Tick) {
        auto *Hit=Shot.GetCharacterById(Target); auto *Control=Base.GetCharacterById(Target);
        if(!Hit || !Control) return false;
        if(!FreezePrediction::Frozen(*Hit) && FreezePrediction::Frozen(*Control) && !FreezePrediction::At(Shot,Target,Hit->Core()->m_Pos)) return true;
        if(!Step(Shot,Shooter,Input) || !Step(Base,Shooter,Input)) return false;
    }
    return false;
}
inline std::optional<vec2> FindRescue(CGameWorld &World,int Shooter,int Target,CNetObj_PlayerInput Input)
{
    const auto *D=World.GetCharacterById(Shooter); const auto *O=World.GetCharacterById(Target);
    if(!D || !O || !FreezePrediction::Frozen(*O) || FreezePrediction::At(World,Target,O->Core()->m_Pos)) return {};
    const vec2 Delta=O->Core()->m_Pos-D->Core()->m_Pos;
    if(length(Delta)<.001f) return {};
    const vec2 Direct=Quantize(normalize(Delta));
    if(LaserRescue(World,Shooter,Target,Input,Direct)) return Direct;
    const int64_t Deadline=time_get_impl()+time_freq()*2/1000;
    for(int Ray=0;Ray<24 && time_get_impl()<Deadline;++Ray) {
        const vec2 Aim=direction(Ray*2.f*pi/24.f);
        if(LaserRescue(World,Shooter,Target,Input,Aim)) return Quantize(Aim);
    }
    return {};
}
inline std::optional<vec2> ShotgunBoost(CGameWorld &Source,int Id,CNetObj_PlayerInput Input,vec2 Desired,bool CorrectMissclick=false)
{
    auto *Char=Source.GetCharacterById(Id);
    if(!Char || !Source.m_WorldConfig.m_IsDDRace || FreezePrediction::Frozen(*Char) || length(Desired)<.001f) return {};
    Desired=normalize(Desired);
    constexpr int Steps=36;
    std::array<vec2,Steps> Velocity;
    CGameWorld Base; Copy(Base,Source,Id);
    for(int Tick=0;Tick<Steps;++Tick) {
        if(!Step(Base,Id,Input)) return {};
        Velocity[Tick]=Base.GetCharacterById(Id)->Core()->m_Vel;
    }
    float Best=-1e30f; std::optional<vec2> Result;
    const int64_t Deadline=time_get_impl()+time_freq()*3/1000;
    for(int Ray=0;Ray<32 && time_get_impl()<Deadline;++Ray) {
        const int Offset=CorrectMissclick?((Ray+1)/2)*(Ray%2?1:-1):Ray;
        const vec2 Aim=Quantize(direction(angle(Desired)+Offset*2.f*pi/32.f));
        CGameWorld Shot; Copy(Shot,Source,Id);
        auto *Local=Shot.GetCharacterById(Id);
        new CLaser(&Shot,Local->Core()->m_Pos,Aim,Local->Core()->m_Tuning.m_LaserReach,Id,WEAPON_SHOTGUN);
        float Gain=0; int Hit=-1; bool Safe=true;
        for(int Tick=0;Tick<Steps && time_get_impl()<Deadline;++Tick) {
            if(!Step(Shot,Id,Input)) { Safe=false; break; }
            Local=Shot.GetCharacterById(Id);
            if(FreezePrediction::Frozen(*Local) || FreezePrediction::At(Shot,Id,Local->Core()->m_Pos)) { Safe=false; break; }
            const vec2 Change=Local->Core()->m_Vel-Velocity[Tick];
            const float Delta=CorrectMissclick?length(Change):dot(Change,Desired);
            if(Hit<0 && Delta>.5f) { Hit=Tick; Gain=Delta; }
            if(Hit>=0 && Tick>=Hit+6) break;
            if(Tick==Steps-1 || time_get_impl()>=Deadline) Safe=false;
        }
        const float Score=CorrectMissclick?-std::acos(std::clamp(dot(Aim,Desired),-1.f,1.f)):Gain;
        if(Safe && Hit>=0 && time_get_impl()<Deadline && Score>Best) {
            Best=Score; Result=Aim;
            if(CorrectMissclick) return Result; // Search starts at the cursor, then alternates nearest angles.
        }
    }
    return Result;
}
inline bool WeaponRay(CGameWorld &World,int Id,int Target,int Weapon,const CNetObj_PlayerInput &Input,vec2 Aim)
{
    auto *Local=World.GetCharacterById(Id); auto *Other=World.GetCharacterById(Target);
    if(!Local || !Other || !Local->CanCollide(Target)) return false;
    Aim=Quantize(Aim); const vec2 Origin=Local->Core()->m_Pos;
    if(Weapon==WEAPON_HAMMER || Weapon==WEAPON_NINJA) {
        const float Range=Weapon==WEAPON_HAMMER?63.f:200.f;
        return distance(Origin,Other->Core()->m_Pos)<Range && !World.Collision()->IntersectLine(Origin,Other->Core()->m_Pos,nullptr,nullptr);
    }
    const auto &T=Local->Core()->m_Tuning;
    if(Weapon==WEAPON_LASER || (Weapon==WEAPON_SHOTGUN && World.m_WorldConfig.m_IsDDRace)) {
        if((Weapon==WEAPON_LASER && Local->LaserHitDisabled()) || (Weapon==WEAPON_SHOTGUN && Local->ShotgunHitDisabled())) return false;
        vec2 End=Origin+Aim*float(T.m_LaserReach),At;
        World.Collision()->IntersectLineTeleWeapon(Origin,End,nullptr,&End);
        auto *Hit=World.IntersectCharacter(Origin,End,0.f,At,Local,Id);
        return Hit && Hit->GetCid()==Target;
    }
    const float Speed=Weapon==WEAPON_GRENADE?float(T.m_GrenadeSpeed):Weapon==WEAPON_SHOTGUN?float(T.m_ShotgunSpeed):float(T.m_GunSpeed);
    const float Curve=Weapon==WEAPON_GRENADE?float(T.m_GrenadeCurvature):Weapon==WEAPON_SHOTGUN?float(T.m_ShotgunCurvature):float(T.m_GunCurvature);
    const float Life=Weapon==WEAPON_GRENADE?float(T.m_GrenadeLifetime):Weapon==WEAPON_SHOTGUN?float(T.m_ShotgunLifetime):float(T.m_GunLifetime);
    CGameWorld Sim; Copy(Sim,World,Id);
    const vec2 Start=Origin+Aim*(CCharacterCore::PhysicalSize()*.75f);
    vec2 Previous=Start;
    for(int Tick=1;Tick<=std::min(80,int(Life*World.GameTickSpeed()));++Tick) {
        const vec2 Next=CalcPos(Start,Aim,Curve,Speed,float(Tick)/World.GameTickSpeed());
        vec2 End,At;
        const bool Wall=Sim.Collision()->IntersectLine(Previous,Next,&End,nullptr)!=0;
        auto *Hit=Sim.IntersectCharacter(Previous,End,6.f,At,Sim.GetCharacterById(Id),Id);
        if(Hit) return Hit->GetCid()==Target;
        if(Wall || !Step(Sim,Id,Input)) return false;
        Previous=Next;
    }
    return false;
}
inline std::optional<vec2> FindWeaponAim(CGameWorld &World,int Id,int Weapon,CNetObj_PlayerInput Input,vec2 Mouse,float HalfFov,bool PreferFrozen)
{
    auto *Local=World.GetCharacterById(Id); if(!Local) return {};
    const vec2 Origin=Local->Core()->m_Pos;
    float Best=1e30f; std::optional<vec2> Result;
    const auto &T=Local->Core()->m_Tuning;
    const int64_t Deadline=time_get_impl()+time_freq()*2/1000;
    for(int Target=0;Target<MAX_CLIENTS && time_get_impl()<Deadline;++Target) {
        auto *Other=World.GetCharacterById(Target);
        if(Target==Id || !Other || !Local->CanCollide(Target)) continue;
        const vec2 Delta=Other->Core()->m_Pos-Origin; const float Dist=length(Delta);
        if(Dist<.001f || Dist>2000.f || !MioAimFov::Contains(Origin,Other->Core()->m_Pos,Mouse,HalfFov)) continue;
        const bool Ballistic=Weapon==WEAPON_GUN || Weapon==WEAPON_GRENADE || (Weapon==WEAPON_SHOTGUN && !World.m_WorldConfig.m_IsDDRace);
        const float Speed=Weapon==WEAPON_GRENADE?float(T.m_GrenadeSpeed):Weapon==WEAPON_SHOTGUN?float(T.m_ShotgunSpeed):float(T.m_GunSpeed);
        const float Curve=Weapon==WEAPON_GRENADE?float(T.m_GrenadeCurvature):Weapon==WEAPON_SHOTGUN?float(T.m_ShotgunCurvature):float(T.m_GunCurvature);
        vec2 Corrected=Delta;
        if(Ballistic) for(int Pass=0;Pass<5;++Pass) {
            const float Time=length(Corrected)/std::max(1.f,Speed),Ticks=Time*World.GameTickSpeed();
            Corrected=Delta+Other->Core()->m_Vel*Ticks;
            if(!Other->IsGrounded()) Corrected.y+=float(Other->Core()->m_Tuning.m_Gravity)*Ticks*(Ticks+1)*.5f;
            Corrected.y-=Curve/10000.f*(Time*Speed)*(Time*Speed);
        }
        if(length(Corrected)<.001f) continue;
        const vec2 Aim=Quantize(normalize(Corrected));
        if(!MioAimFov::Contains(vec2(0,0),Aim,Mouse,HalfFov)) continue;
        const float Score=std::acos(std::clamp(dot(MioAimFov::Direction(Mouse),Aim),-1.f,1.f))*3200.f+Dist*.01f-(PreferFrozen && FreezePrediction::Frozen(*Other)?20000.f:0.f);
        if(Score<Best && WeaponRay(World,Id,Target,Weapon,Input,Aim)) { Best=Score; Result=Aim; }
    }
    return Result;
}
}
#endif
