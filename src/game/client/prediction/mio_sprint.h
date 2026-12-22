#ifndef GAME_CLIENT_PREDICTION_MIO_SPRINT_H
#define GAME_CLIENT_PREDICTION_MIO_SPRINT_H

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/client/prediction/gameworld.h>

namespace MioSprint
{
inline float AngleDegrees(int Direction,int Sample)
{
    return Direction>0 ? 5.3f+(9.f-5.3f)*Sample/2.f : 171.f+(175.66f-171.f)*Sample/2.f;
}
// Compare a short hook pulse against the same movement without an injected hook.
// Scratch worlds suppress all effects and leave live prediction untouched.
inline bool Helps(CGameWorld &Source, int Id, CNetObj_PlayerInput Input, vec2 Aim)
{
    vec2 End[2];
    for(int Variant = 0; Variant < 2; ++Variant)
    {
        CGameWorld World;
        World.CopyWorldClean(&Source);
        World.m_WorldConfig.m_PredictEvents = false;
        World.m_PredictedEvents.clear();
        auto *pChar = World.GetCharacterById(Id);
        if(!pChar) return false;
        vec2 Previous = pChar->Core()->m_Pos;
        for(int Tick = 0; Tick < 10; ++Tick)
        {
            auto Step = Input;
            if(Variant == 1 && Tick < 5)
            {
                Step.m_Hook = 1;
                Step.m_TargetX = int(Aim.x);
                Step.m_TargetY = int(Aim.y);
            }
            else Step.m_Hook = 0;
            pChar->OnDirectInput(&Step);
            ++World.m_GameTick;
            pChar->OnPredictedInput(&Step);
            World.Tick();
            pChar = World.GetCharacterById(Id);
            if(!pChar || FreezePrediction::Frozen(*pChar) || distance(Previous, pChar->Core()->m_Pos) > 64.f)
                return false;
            if(Variant == 1 && pChar->Core()->HookedPlayer() >= 0) return false;
            Previous = pChar->Core()->m_Pos;
        }
        End[Variant] = pChar->Core()->m_Pos;
    }
    return (End[1].x - End[0].x) * Input.m_Direction > .5f && std::abs(End[1].y - End[0].y) < 10.f;
}
}
#endif
