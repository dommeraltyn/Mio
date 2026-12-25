// Mio: inert stand-ins for the Null systems the avoid engine watches.
// The ported engine keeps its exact shape; these just answer "nothing to see".
#ifndef GAME_CLIENT_NULL_NULL_COMPAT_H
#define GAME_CLIENT_NULL_NULL_COMPAT_H

#include <generated/protocol.h>

#include <game/teamscore.h>
#include <game/client/prediction/entities/character.h>

#include "auth.h"

class CNullSim;

class CNullAfk
{
public:
        bool IsAfk(int) const { return false; }
};

class CNullSerial
{
public:
        bool Driving() const { return false; }
        int Target() const { return -1; }
        const CNetObj_PlayerInput &Wanted() const
        {
                static CNetObj_PlayerInput Zero;
                return Zero;
        }
};

class CNullFlyMode
{
public:
        bool HandsOffActive() const { return false; }
        int HandsOffAttack() const { return -1; }
        void ApplyHandsOff(CNetObj_PlayerInput *) const {}
        int CheckCommittedPlan(CNullSim *, const CNetObj_PlayerInput &, int, int) { return -1; }
};

class CNullHud
{
public:
        bool SuspendAvoid() const { return false; }
};

class CNullTas
{
public:
        bool Editing() const { return false; }
};

// ── DDNet 19.8 ↔ 20.0 compatibility shims ──────────────────────────────────

// DDNet 20 renamed/square-bracketed this; 19.8 has no helper.
inline float distance_squared(vec2 a, vec2 b)
{
        const vec2 d = a - b;
        return d.x * d.x + d.y * d.y;
}

// DDNet 20: CTeamsCore::TeamSuper(). 19.8 predates the DDRace64 legacy super,
// so only the vanilla and DDRace16 cases exist here.
inline int MioNullTeamSuper(const CTeamsCore &Teams)
{
        return Teams.m_IsDDRace16 ? VANILLA_TEAM_SUPER : TEAM_SUPER;
}

#endif // GAME_CLIENT_NULL_NULL_COMPAT_H
