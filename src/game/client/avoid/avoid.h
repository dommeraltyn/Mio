#ifndef GAME_CLIENT_AVOID_AVOID_H
#define GAME_CLIENT_AVOID_AVOID_H

#include "blatant.h"

#include <generated/protocol.h>

class CGameClient;

namespace OpenKrx
{
	// Glue between DDNet's input/render loop and the recovered KRX planner.
	// Mio port of the KRX Avoid (altynekst/Nullcki): blatant agent.
	class CAvoid
	{
	public:
		void OnReset();
		void Render(CGameClient *pGameClient);
		// Called on the final input stage of CGameClient::OnSnapInput, matching
		// KRX's overridden SnapInput ordering.
		CNetObj_PlayerInput AdjustInput(CGameClient *pGameClient, CNetObj_PlayerInput Input, int ClientId, vec2 MouseAim, bool ManualHook);
		bool Active() const;

		CBlatantPlanner &Planner() { return m_Planner; }
		const CBlatantPlanner &Planner() const { return m_Planner; }

	private:
		CBlatantPlanner m_Planner;
		bool m_WasActive = false;
		int m_LastClientId = -1;
		int m_LastSlot = -1;
		int m_DebugCounter = 0;
		bool m_OwnsHook = false;
	};

	CBlatantSettings SettingsFromConfig();
	// Shared gates for both agents (blatant and legit).
	bool AvoidCharacterFrozen(CGameClient *pGameClient, int ClientId);
	bool AvoidSuspendAfk(CGameClient *pGameClient);
}

#endif
