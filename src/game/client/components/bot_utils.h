/* (c) DDNet bot mod. Small helpers shared by the remaining bots (AutoUnfreeze, TAS, FentBot). */
#ifndef GAME_CLIENT_COMPONENTS_BOT_UTILS_H
#define GAME_CLIENT_COMPONENTS_BOT_UTILS_H

#include <game/client/prediction/entity.h>
#include <game/client/prediction/gameworld.h>

#include <chrono>
#include <cstdint>
#include <utility>
#include <vector>

// DDNet's time_get() is cached per frame, so it can't measure how long a planner has been running.
// The bots use a real clock for their CPU budgets.
inline int64_t BotNow()
{
	return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
inline int64_t BotFreq()
{
	return 1000000000;
}

// Detached simulations must never mutate the source's parent/child links:
// several FentBot workers can copy the same beam entry concurrently.
inline void BotDetachedCopy(CGameWorld &Dst, CGameWorld &Src, bool /*RestoreSrcLinks*/)
{
	Dst.CopyWorldClean(&Src);
	Dst.m_LocalClientId = Src.m_LocalClientId;
}

#endif
