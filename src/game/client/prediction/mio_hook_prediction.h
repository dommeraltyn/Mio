#ifndef GAME_CLIENT_PREDICTION_MIO_HOOK_PREDICTION_H
#define GAME_CLIENT_PREDICTION_MIO_HOOK_PREDICTION_H
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <algorithm>
#include <cmath>
namespace MioHookPrediction
{
inline bool Hits(CGameWorld &Source, int LocalId, int Target, CNetObj_PlayerInput Input, vec2 Dir, float Reach)
{
    auto *pSource=Source.GetCharacterById(LocalId);
    if(!pSource || pSource->Core()->m_HookState!=HOOK_IDLE || !pSource->CanCollide(Target) || pSource->Core()->m_HookHitDisabled) return false;
    CGameWorld Test;
    Test.CopyWorldClean(&Source);
    Test.m_LocalClientId=LocalId;
    Test.m_WorldConfig.m_PredictEvents=false;
    Test.m_WorldConfig.m_PredictWeapons=false;
    Test.m_PredictedEvents.clear();
    Input.m_TargetX=round_to_int(Dir.x*1000.f);
    Input.m_TargetY=round_to_int(Dir.y*1000.f);
    Input.m_Hook=1;
    Input.m_Fire=(Input.m_Fire+(Input.m_Fire&1))&INPUT_STATE_MASK;
    const int Steps=std::clamp(int(std::ceil(Reach/std::max(1.f,float(pSource->Core()->m_Tuning.m_HookFireSpeed))))+3,2,32);
    for(int Tick=0;Tick<Steps;++Tick)
    {
        auto *pLocal=Test.GetCharacterById(LocalId);if(!pLocal) return false;
        pLocal->OnDirectInput(&Input);++Test.m_GameTick;pLocal->OnPredictedInput(&Input);Test.Tick();
        pLocal=Test.GetCharacterById(LocalId);if(!pLocal) return false;
        const auto *pCore=pLocal->Core();
        if(pCore->m_HookState==HOOK_GRABBED) return pCore->HookedPlayer()==Target;
        if(pCore->m_HookState>=HOOK_RETRACT_START && pCore->m_HookState!=HOOK_FLYING) return false;
    }
    return false;
}
}
#endif
