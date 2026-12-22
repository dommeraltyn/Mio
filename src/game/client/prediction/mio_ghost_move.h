#ifndef GAME_CLIENT_PREDICTION_MIO_GHOST_MOVE_H
#define GAME_CLIENT_PREDICTION_MIO_GHOST_MOVE_H
#include <game/client/prediction/auto_drag.h>
#include <game/client/prediction/freeze_utils.h>
namespace MioGhostMove
{
struct SOptions { int m_Target = 0, m_Range = 380, m_Cycle = 6; };
inline bool Apply(CGameWorld &World, int Id, int Tick, CNetObj_PlayerInput &Input, const SOptions &Options)
{
    auto *pChar = World.GetCharacterById(Id);
    if(!pChar || !World.Collision() || FreezePrediction::Frozen(*pChar) || Input.m_Hook) return false;
    const auto *pCore = pChar->Core();
    const vec2 Pos = pCore->m_Pos;
    const float Range = std::min(float(Options.m_Range), float(pCore->m_Tuning.m_HookLength));
    vec2 BestAim(0, -1); float Best = Range + 1.f;
    bool Found = false;
    if(Options.m_Target != 1)
        for(int Ray = 0; Ray < 96; ++Ray)
        {
            const vec2 Dir = direction(2.f * pi * Ray / 96.f); vec2 Hit, Before;
            if(World.Collision()->IntersectLineTeleHook(Pos, Pos + Dir * Range, &Hit, &Before) != TILE_SOLID) continue;
            const float Dist = distance(Pos, Hit);
            if(Dist <= 4.f || Dist >= Best) continue;
            bool Blocked = false;
            for(int Other=0;Other<MAX_CLIENTS;++Other)
            {
                const auto *pOther=World.GetCharacterById(Other); vec2 Closest;
                if(!pOther || Other==Id || !pChar->CanCollide(Other)) continue;
                if(closest_point_on_line(Pos+Dir*42.f,Hit,pOther->Core()->m_Pos,Closest) &&
                    distance(Closest,pOther->Core()->m_Pos)<30.f) { Blocked=true; break; }
            }
            if(!Blocked) { Found = true; Best = Dist; BestAim = Dir; }
        }
    if(Options.m_Target != 0)
        for(int Other = 0; Other < MAX_CLIENTS; ++Other)
        {
            auto *pOther = World.GetCharacterById(Other);
            if(!pOther || Other == Id || !pChar->CanCollide(Other)) continue;
            const float Dist = distance(Pos, pOther->Core()->m_Pos); vec2 Aim;
            if(Dist < Best && MioAutoDrag::FindAim(World, Id, Other, Range, vec2(0,-1), -1.f, Aim))
            { Found = true; Best = Dist; BestAim = Aim; }
        }
    if(Found)
    {
        Input.m_TargetX = int(BestAim.x * 1000.f); Input.m_TargetY = int(BestAim.y * 1000.f);
        Input.m_Hook = Tick % std::max(2, Options.m_Cycle) != 0;
        return true;
    }
    return false;
}
}
#endif
