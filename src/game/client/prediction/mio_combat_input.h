#ifndef GAME_CLIENT_PREDICTION_MIO_COMBAT_INPUT_H
#define GAME_CLIENT_PREDICTION_MIO_COMBAT_INPUT_H
#include <game/client/prediction/freeze_utils.h>
#include <array>

namespace MioCombatInput
{
inline int AuraTarget(CGameWorld &World, int Id, bool HitFrozen, const std::array<bool, MAX_CLIENTS> &Ignored)
{
    auto *pLocal = World.GetCharacterById(Id);
    if(!pLocal || !World.Collision() || pLocal->Core()->m_HammerHitDisabled) return -1;
    const vec2 Pos = pLocal->Core()->m_Pos;
    float Best = 1e30f;
    int Target = -1;
    for(int Other = 0; Other < MAX_CLIENTS; ++Other)
    {
        const auto *pOther = World.GetCharacterById(Other);
        if(!pOther || Other == Id || Ignored[Other] || !pLocal->CanCollide(Other)) continue;
        if(!HitFrozen && (FreezePrediction::Frozen(*pOther) || FreezePrediction::At(World, Other, pOther->Core()->m_Pos))) continue;
        const vec2 Delta = pOther->Core()->m_Pos - Pos;
        const float Dist = length(Delta);
        // Native hammer origin: 0.75 * tee radius; hit radius: 0.5 * tee radius + target radius.
        if(Dist >= Best || Dist >= CCharacterCore::PhysicalSize() * 2.25f) continue;
        if(World.Collision()->IntersectLine(Pos, pOther->Core()->m_Pos, nullptr, nullptr)) continue;
        Best = Dist; Target = Other;
    }
    return Target;
}

class CFirePulse
{
    int m_Id = -1, m_Tick = -1, m_Next = -1, m_Fire = 0;
    bool m_Owned = false;
public:
    void Reset() { *this = {}; }
    bool Stop(int &Fire)
    {
        const bool Owned=m_Owned;
        if(Owned) Fire=(Fire+(Fire&1))&INPUT_STATE_MASK;
        Reset();return Owned;
    }
    // Cache the outgoing edge for the entire network tick. Never rewind a six-bit fire counter.
    bool Apply(int Id, int Tick, int TickSpeed, int Cps, bool Trigger, bool Ready, int &Fire)
    {
        if(Id != m_Id || Tick < m_Tick || Tick - m_Tick > TickSpeed * 2)
        { Reset(); m_Id = Id; }
        if(!Trigger)
        {
            if(!m_Owned) return false;
            Fire = (Fire + (Fire & 1)) & INPUT_STATE_MASK;
            m_Owned = false; m_Tick = -1; m_Next = -1;
            return true;
        }
        if(!m_Owned || Tick != m_Tick)
        {
            m_Fire = (Fire + (Fire & 1)) & INPUT_STATE_MASK;
            if(Ready && Tick >= m_Next)
            {
                m_Fire = (m_Fire + 1) & INPUT_STATE_MASK;
                m_Next = Tick + std::max(1, (TickSpeed + std::max(1,Cps) - 1) / std::max(1,Cps));
            }
            m_Tick = Tick; m_Owned = true;
        }
        Fire = m_Fire;
        return true;
    }
};
}
#endif
