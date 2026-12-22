/* (c) MioClient bot mod. Spawn Block / Edge Block / shared bot settings.
 *
 * The settings live OUTSIDE CConfig on purpose: the client ships `engine/shared/config.h`
 * separately, so new members cannot be added there. Instead the ints below are exposed as
 * regular console commands (cl_mio_*) and persisted through the TCLIENT config domain
 * (IConfigManager::RegisterCallback + WriteLine), exactly like warlist/bindchat do.
 * The ClickGUI rows point at these ints through SRow::m_pExt. */
#ifndef GAME_CLIENT_COMPONENTS_MIO_BOTS_H
#define GAME_CLIENT_COMPONENTS_MIO_BOTS_H

#include <generated/protocol.h>
#include <memory>
class CHttpRequest;
#include "mio_block_planner_state.h"

class CGameWorld;
class CCharacter;

struct SMioBotsSettings
{
	int m_EdgeBlock = 0; // Movement: forbid walking off an edge
	int m_ApiEnabled = 0;
	char m_aApiUrl[512] = "";
	char m_aApiToken[192] = ""; // memory only, never written to config
	char m_aApiProxy[512] = ""; // inference HTTP transport only
	int m_SmartBlock = 0; // 27-tick physics planner, refreshed every two ticks
	int m_SpawnBlock = 0; // Combat: infinite hook/block bot (never hooks our own two tees)
	int m_SpawnBlockRange = 500; // hook search range in pixels
	int m_SpawnBlockFreezeReset = 3; // seconds continuously frozen before respawning
	int m_AutoRehook = 0; // reacquire the previously held tee after a release
	int m_SpawnBlockBoth = 1; // block with both our tees (main + dummy)
	int m_PortalDurationMs = 1300; // Jump Circles effect duration (ms)
};

extern SMioBotsSettings g_MioBots;

// per-connection state of the Spawn Block bot
struct SMioBlockState
{
	MioBlock::SState m_Planner{};
	std::shared_ptr<CHttpRequest> m_pApiRequest;
	int m_ApiTick = -1;
	int m_ApiWorldTick = -1;
	char m_aApiRequestUrl[512] = "";
	int m_Tick = -1;
	int m_ClientId = -1;
	int m_ResetCount = 0;
	int m_FrozenSince = -1;
	int m_LastReset = -1;
	CNetObj_PlayerInput m_Input{};
	int m_Target = -1; // currently selected victim
	int m_DragTicks = 0; // ticks we have been dragging the grabbed target
	int m_ReleaseTicks = 0; // ticks spent releasing the hook (idle reset)
	int m_StrafeTicks = 0; // strafe alternation counter
	int m_StrafeDir = 1; // current a/d direction
	int m_BlindHookTicks = 0; // blind hook cycle (no prediction available)
	int m_BlindFireTicks = 0; // blind hammer cycle (no prediction available)
};

// Simulates `Dir` walking for a few ticks from the current state. Returns true when the move
// would leave the tee falling into a pit (no ground/death below) and, when CheckFreeze is set,
// when it would touch freeze. Jump/hook are never part of the probe.
bool MioMoveDangerous(CGameWorld &World, int LocalId, int Dir, bool CheckFreeze, int Horizon = 12);

#endif
