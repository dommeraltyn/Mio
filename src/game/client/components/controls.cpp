#include <game/client/prediction/edge_block.h>
/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#include "controls.h"
#include "mio_input_actions.h"
#include <game/client/prediction/mio_aim_fov.h>

#include "bot_local_only.h"

#include <base/math.h>
#include <base/time.h>
#include <base/vmath.h>

#include <engine/client.h>
#include <engine/shared/config.h>

#include <generated/protocol.h>

#include <game/client/components/camera.h>
#include <game/client/components/chat.h>
#include <game/client/components/menus.h>
#include <game/client/components/scoreboard.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/auto_drag.h>
#include <game/client/prediction/mio_ghost_move.h>
#include <game/client/prediction/mio_sprint.h>
#include <game/client/prediction/mio_traversal.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/collision.h>

CControls::CControls()
{
	mem_zero(&m_aLastData, sizeof(m_aLastData));
	std::fill(std::begin(m_aMousePos), std::end(m_aMousePos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aMousePosOnAction), std::end(m_aMousePosOnAction), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aTargetPos), std::end(m_aTargetPos), vec2(0.0f, 0.0f));
	std::fill(std::begin(m_aMouseInputType), std::end(m_aMouseInputType), EMouseInputType::ABSOLUTE);
}

void CControls::OnInterfacesInit(CGameClient *pClient)
{
	CComponent::OnInterfacesInit(pClient);

	pClient->m_AutoUnfreeze.OnInterfacesInit(pClient);
	pClient->m_Tas.OnInterfacesInit(pClient);
	pClient->m_FentBot.OnInterfacesInit(pClient);
}

void CControls::OnReset()
{
	ResetInput(0);
	ResetInput(1);

	for(int &AmmoCount : m_aAmmoCount)
		AmmoCount = 0;

	m_LastSendTime = 0;
	m_ZzFngDecisionValid = false;
	m_ZzFngDecisionTick = -1;

	GameClient()->m_AutoUnfreeze.OnReset();
	GameClient()->m_Tas.OnReset();
	GameClient()->m_FentBot.OnReset();
}

void CControls::OnMapLoad()
{
	GameClient()->m_AutoUnfreeze.OnMapLoad();
	GameClient()->m_Tas.OnMapLoad();
	GameClient()->m_FentBot.OnMapLoad();
}

void CControls::ResetInput(int Dummy)
{
    m_aMioMovement[Dummy] = {};
	m_aLastData[Dummy].m_Direction = 0;
	// simulate releasing the fire button
	if((m_aLastData[Dummy].m_Fire & 1) != 0)
		m_aLastData[Dummy].m_Fire++;
	m_aLastData[Dummy].m_Fire &= INPUT_STATE_MASK;
	m_aLastData[Dummy].m_Jump = 0;
	m_aInputData[Dummy] = m_aLastData[Dummy];

	m_aInputDirectionLeft[Dummy] = 0;
	m_aInputDirectionRight[Dummy] = 0;
	m_aSaveInBlock[Dummy] = 0;
	m_aAutoDragHeld[Dummy] = 0;
	m_aAutoDragTarget[Dummy] = -1;
	m_aAutoDragBotHook[Dummy] = 0;
	m_aHoldJumpUntil[Dummy] = 0;
	m_aHoldJumpDirection[Dummy] = 0;
	m_aAssistTick[Dummy] = -1;
	m_aAssistVelocity[Dummy] = vec2(0, 0);
	ResetSpawnBlock(Dummy);
	m_aRehook[Dummy] = {};
    m_aMiddleCombo[Dummy] = {};
    m_aMultiTaskActive[Dummy] = false;
    m_aMultiCombat[Dummy] = {};
}

void CControls::OnPlayerDeath()
{
    for(auto &Movement : m_aMioMovement) Movement = {};
	std::fill(std::begin(m_aAutoDragTarget), std::end(m_aAutoDragTarget), -1);
	std::fill(std::begin(m_aAutoDragBotHook), std::end(m_aAutoDragBotHook), 0);
	std::fill(std::begin(m_aHoldJumpUntil), std::end(m_aHoldJumpUntil), 0);
	std::fill(std::begin(m_aAssistTick), std::end(m_aAssistTick), -1);
	if(g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled)
		ResetSpawnBlock(g_Config.m_ClDummy);
	else
		ResetSpawnBlockAll();
	for(auto &State : m_aRehook)
		State = {};
	for(int &AmmoCount : m_aAmmoCount)
		AmmoCount = 0;
}

struct CInputState
{
	CControls *m_pControls;
	int *m_apVariables[NUM_DUMMIES];
};

void CControls::ConKeyInputState(IConsole::IResult *pResult, void *pUserData)
{
	CInputState *pState = (CInputState *)pUserData;

	if(pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active)
		return;

	*pState->m_apVariables[g_Config.m_ClDummy] = pResult->GetInteger(0);
}

void CControls::ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData)
{
	CInputState *pState = (CInputState *)pUserData;

	if((pState->m_pControls->GameClient()->m_GameInfo.m_BugDDRaceInput && pState->m_pControls->GameClient()->m_Snap.m_SpecInfo.m_Active) || pState->m_pControls->GameClient()->m_Spectator.IsActive())
		return;

	int *pVariable = pState->m_apVariables[g_Config.m_ClDummy];
	if(((*pVariable) & 1) != pResult->GetInteger(0))
		(*pVariable)++;
	*pVariable &= INPUT_STATE_MASK;
}

struct CInputSet
{
	CControls *m_pControls;
	int *m_apVariables[NUM_DUMMIES];
	int m_Value;
};

struct CInputToggle
{
	int *m_pVariable;
};

static void ConKeyToggle(IConsole::IResult *pResult, void *pUserData)
{
	CInputToggle *pToggle = (CInputToggle *)pUserData;
	if(pResult->GetInteger(0))
		*pToggle->m_pVariable ^= 1;
}

struct CInputToggleOnce
{
	int *m_pVariable;
	bool m_WasDown;
};

static void ConKeyToggleOnce(IConsole::IResult *pResult, void *pUserData)
{
	CInputToggleOnce *pToggle = (CInputToggleOnce *)pUserData;
	const bool Down = pResult->GetInteger(0) != 0;
	if(Down && !pToggle->m_WasDown)
		*pToggle->m_pVariable ^= 1;
	pToggle->m_WasDown = Down;
}

struct CFentBotWaypointKey
{
	CControls *m_pControls;
	CGameClient *m_pGameClient;
	bool m_WasDown;
};

static void ConKeyFentBotWaypoint(IConsole::IResult *pResult, void *pUserData)
{
	CFentBotWaypointKey *pKey = (CFentBotWaypointKey *)pUserData;
	const bool Down = pResult->GetInteger(0) != 0;
	if(Down && !pKey->m_WasDown)
	{
		CGameClient *pGameClient = pKey->m_pGameClient;
		if(pGameClient->FentBotHasWaypoint())
			pGameClient->FentBotClearWaypoint();
		else
		{
			if(pGameClient->m_Snap.m_pLocalCharacter)
			{
				const int LocalId = pGameClient->m_Snap.m_LocalClientId;
				const vec2 LocalPos = pGameClient->m_aClients[LocalId].m_RegularPredicted.m_Pos;
				vec2 Aim((float)pGameClient->m_Controls.m_aInputData[g_Config.m_ClDummy].m_TargetX, (float)pGameClient->m_Controls.m_aInputData[g_Config.m_ClDummy].m_TargetY);
				if(length(Aim) < 0.001f)
					Aim = vec2(1.0f, 0.0f);
				Aim = normalize(Aim);
				vec2 HitPos;
				pGameClient->Collision()->IntersectLine(LocalPos, LocalPos + Aim * 2000.0f, &HitPos, nullptr);
				pGameClient->FentBotSetWaypoint(HitPos);
			}
		}
	}
	pKey->m_WasDown = Down;
}

void CControls::ConKeyInputSet(IConsole::IResult *pResult, void *pUserData)
{
	CInputSet *pSet = (CInputSet *)pUserData;
	if(pResult->GetInteger(0))
	{
		*pSet->m_apVariables[g_Config.m_ClDummy] = pSet->m_Value;
	}
}

void CControls::ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData)
{
	CInputSet *pSet = (CInputSet *)pUserData;
	ConKeyInputCounter(pResult, pSet);
	pSet->m_pControls->m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = 0;
}

void CControls::OnConsoleInit()
{
	// game commands
	{
		static CInputState s_State = {this, {&m_aInputDirectionLeft[0], &m_aInputDirectionLeft[1]}};
		Console()->Register("+left", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move left");
	}
	{
		static CInputState s_State = {this, {&m_aInputDirectionRight[0], &m_aInputDirectionRight[1]}};
		Console()->Register("+right", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Move right");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Jump, &m_aInputData[1].m_Jump}};
		Console()->Register("+jump", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Jump");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Hook, &m_aInputData[1].m_Hook}};
		Console()->Register("+hook", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Hook");
	}
	{
		static CInputState s_State = {this, {&m_aInputData[0].m_Fire, &m_aInputData[1].m_Fire}};
		Console()->Register("+fire", "", CFGFLAG_CLIENT, ConKeyInputCounter, &s_State, "Fire");
	}
	{
		static CInputState s_State = {this, {&m_aShowHookColl[0], &m_aShowHookColl[1]}};
		Console()->Register("+showhookcoll", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "Show Hook Collision");
	}

	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 1};
		Console()->Register("+weapon1", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to hammer");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 2};
		Console()->Register("+weapon2", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to gun");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 3};
		Console()->Register("+weapon3", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to shotgun");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 4};
		Console()->Register("+weapon4", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to grenade");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_WantedWeapon, &m_aInputData[1].m_WantedWeapon}, 5};
		Console()->Register("+weapon5", "", CFGFLAG_CLIENT, ConKeyInputSet, &s_Set, "Switch to laser");
	}

	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_NextWeapon, &m_aInputData[1].m_NextWeapon}, 0};
		Console()->Register("+nextweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to next weapon");
	}
	{
		static CInputSet s_Set = {this, {&m_aInputData[0].m_PrevWeapon, &m_aInputData[1].m_PrevWeapon}, 0};
		Console()->Register("+prevweapon", "", CFGFLAG_CLIENT, ConKeyInputNextPrevWeapon, &s_Set, "Switch to previous weapon");
	}

	// MioClient
	{
		static CInputToggleOnce s_Toggle = {&g_Config.m_ClZzAimbotEnabled, false};
		static CInputToggle s_ToggleLegacy = {&g_Config.m_ClZzAimbotEnabled};
		// Note: for +commands, the console injects the stroke argument before parsing,
		// so the params string must be empty.
		Console()->Register("+zz_aimbot_toggle", "", CFGFLAG_CLIENT, ConKeyToggleOnce, &s_Toggle, "MioClient: toggle aimbot");
		Console()->Register("zz_aimbot_toggle", "", CFGFLAG_CLIENT, ConKeyToggle, &s_ToggleLegacy, "MioClient: toggle aimbot (legacy)");
	}
	{
		static CInputToggleOnce s_Toggle = {&g_Config.m_ClZzAvoidEnabled, false};
		static CInputToggle s_ToggleLegacy = {&g_Config.m_ClZzAvoidEnabled};
		Console()->Register("+zz_avoid_toggle", "", CFGFLAG_CLIENT, ConKeyToggleOnce, &s_Toggle, "MioClient: toggle avoid freeze");
		Console()->Register("zz_avoid_toggle", "", CFGFLAG_CLIENT, ConKeyToggle, &s_ToggleLegacy, "MioClient: toggle avoid freeze (legacy)");
	}
	{
		static CFentBotWaypointKey s_Key = {this, GameClient(), false};
		Console()->Register("+zz_fentbot_waypoint", "", CFGFLAG_CLIENT, ConKeyFentBotWaypoint, &s_Key, "MioClient: set/clear FentBot waypoint");
	}
	{
		static CInputState s_State = {this, {&m_aSaveInBlock[0], &m_aSaveInBlock[1]}};
		Console()->Register("+zz_tile_aimbot", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "MioClient: hook a hookable tile in your FOV (hold)");
		Console()->Register("+zz_save_in_block", "", CFGFLAG_CLIENT, ConKeyInputState, &s_State, "MioClient: hook a hookable tile in your FOV (hold) (legacy alias)");
	}

	{
		Console()->Register("+mio_auto_drag", "", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
#ifdef CONF_MIO_FREE
                        return;
#endif
                        auto *p = static_cast<CControls *>(pData);
                        if(pResult->GetInteger(0))
                                p->m_aAutoDragHeld[g_Config.m_ClDummy] = 1;
                        else
                                std::fill(std::begin(p->m_aAutoDragHeld), std::end(p->m_aAutoDragHeld), 0); }, this, "Hold to drag a tee with your hook");
	}

	Console()->Register("mio_assist_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
                auto *p = static_cast<CControls *>(pData);
                const int Conn = g_Config.m_ClDummy;
                const auto *pInput = reinterpret_cast<const CNetObj_PlayerInput *>(p->Client()->GetInput(p->Client()->PredGameTick(Conn)));
                auto *pChar = p->GameClient()->m_RegularPredictedWorld.GetCharacterById(p->GameClient()->m_aLocalIds[Conn]);
                char aBuf[256];
                str_format(aBuf, sizeof(aBuf), "drag=%d held=%d target=%d hold-jump=%d active=%d dir=%d jump=%d hook=%d hooked=%d vel=%.2f,%.2f", MioPremiumFeature(g_Config.m_ClMioAutoDrag),
                        p->m_aAutoDragHeld[Conn], p->m_aAutoDragTarget[Conn], MioPremiumFeature(g_Config.m_ClMioAutoHoldJump),
                        p->m_aHoldJumpUntil[Conn] > p->GameClient()->m_RegularPredictedWorld.m_GameTick,
                        pInput ? pInput->m_Direction : 0, pInput ? pInput->m_Jump : 0, pInput ? pInput->m_Hook : 0,
                        pChar ? pChar->Core()->HookedPlayer() : -1, pChar ? pChar->Core()->m_Vel.x : 0.f, pChar ? pChar->Core()->m_Vel.y : 0.f);
                p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/assist", aBuf); }, this, "Report emitted auto drag and anti-block inputs");

	// Re-apply saved keybind (if any).
	if(g_Config.m_ClZzAimbotKey >= KEY_FIRST && g_Config.m_ClZzAimbotKey < KEY_LAST)
		GameClient()->m_Binds.Bind(g_Config.m_ClZzAimbotKey, "+zz_aimbot_toggle", false, g_Config.m_ClZzAimbotMod);
	if(g_Config.m_ClZzAvoidToggleKey >= KEY_FIRST && g_Config.m_ClZzAvoidToggleKey < KEY_LAST)
		GameClient()->m_Binds.Bind(g_Config.m_ClZzAvoidToggleKey, "+zz_avoid_toggle", false, g_Config.m_ClZzAvoidToggleMod);
	if(g_Config.m_ClZzFentBotWaypointKey >= KEY_FIRST && g_Config.m_ClZzFentBotWaypointKey < KEY_LAST)
		GameClient()->m_Binds.Bind(g_Config.m_ClZzFentBotWaypointKey, "+zz_fentbot_waypoint", false, g_Config.m_ClZzFentBotWaypointMod);

	GameClient()->m_AutoUnfreeze.OnConsoleInit();
	GameClient()->m_Tas.OnConsoleInit();
	GameClient()->m_FentBot.OnConsoleInit();
	MioBotsOnConsoleInit();
}

void CControls::OnMessage(int Msg, void *pRawMsg)
{
	if(Msg == NETMSGTYPE_SV_WEAPONPICKUP)
	{
		CNetMsg_Sv_WeaponPickup *pMsg = (CNetMsg_Sv_WeaponPickup *)pRawMsg;
		if(g_Config.m_ClAutoswitchWeapons)
			m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = pMsg->m_Weapon + 1;
		// We don't really know ammo count, until we'll switch to that weapon, but any non-zero count will suffice here
		m_aAmmoCount[maximum(0, pMsg->m_Weapon % NUM_WEAPONS)] = 10;
	}
}

int CControls::SnapInput(int *pData)
{
	static bool s_AllCopyActive = false;
	if(s_AllCopyActive && !g_Config.m_ClMioAllDummyCopy && !g_Config.m_ClDummyCopyMoves)
	{
		auto &Partner = GameClient()->m_DummyInput;
		Partner.m_Direction = Partner.m_Jump = Partner.m_Hook = 0;
		Partner.m_Fire = (Partner.m_Fire + (Partner.m_Fire & 1)) & INPUT_STATE_MASK;
	}
	s_AllCopyActive = g_Config.m_ClMioAllDummyCopy != 0;

	// update player state
	const bool MultiTask = g_Config.m_ClMioMultiTask && GameClient()->m_Chat.IsActive() &&
        !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_Menus.IsActive();
    if(MultiTask || m_aMultiTaskActive[g_Config.m_ClDummy])
    {
        auto &In = m_aInputData[g_Config.m_ClDummy];
        const bool CanMove = MultiTask || ((!GameClient()->m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !GameClient()->m_Menus.IsActive() && !GameClient()->m_GameConsole.IsActive());
        m_aInputDirectionLeft[g_Config.m_ClDummy] = CanMove && Input()->KeyIsPressed(KEY_A);
        m_aInputDirectionRight[g_Config.m_ClDummy] = CanMove && Input()->KeyIsPressed(KEY_D);
        In.m_Direction = m_aInputDirectionRight[g_Config.m_ClDummy] - m_aInputDirectionLeft[g_Config.m_ClDummy];
        In.m_Jump = CanMove && (Input()->KeyIsPressed(KEY_W) || Input()->KeyIsPressed(KEY_SPACE));
        // Keep independent actions alive even while chat consumes bind events.
        const bool Fire=CanMove && Input()->KeyIsPressed(KEY_MOUSE_1);
        In.m_Hook=CanMove && Input()->KeyIsPressed(KEY_MOUSE_2);
        if(bool(In.m_Fire&1)!=Fire) In.m_Fire=(In.m_Fire+1)&INPUT_STATE_MASK;
    }
    m_aMultiTaskActive[g_Config.m_ClDummy] = MultiTask;
    if(GameClient()->m_Chat.IsActive() && !MultiTask)
        m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_CHATTING;
	else if(GameClient()->m_Menus.IsActive())
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_IN_MENU;
	else
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags = PLAYERFLAG_PLAYING;

	if(GameClient()->m_Scoreboard.IsActive())
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;

	if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Controls.m_aShowHookColl[g_Config.m_ClDummy])
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_AIM;

	if(Client()->ServerCapAnyPlayerFlag() && GameClient()->m_Camera.CamType() == CCamera::CAMTYPE_SPEC)
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_SPEC_CAM;

	switch(m_aMouseInputType[g_Config.m_ClDummy])
	{
	case CControls::EMouseInputType::AUTOMATED:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_ABSOLUTE;
		break;
	case CControls::EMouseInputType::ABSOLUTE:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_ABSOLUTE | PLAYERFLAG_INPUT_MANUAL;
		break;
	case CControls::EMouseInputType::RELATIVE:
		m_aInputData[g_Config.m_ClDummy].m_PlayerFlags |= PLAYERFLAG_INPUT_MANUAL;
		break;
	}

    // TClient
    if(g_Config.m_ClMioBubbleChatSpoof || (g_Config.m_TcHideChatBubbles && Client()->RconAuthed()))
        for(auto &InputData : m_aInputData)
            InputData.m_PlayerFlags &= ~PLAYERFLAG_CHATTING;

    if(g_Config.m_TcNameplatePingCircle)
        for(auto &InputData : m_aInputData)
            InputData.m_PlayerFlags |= PLAYERFLAG_SCOREBOARD;

    bool Send = m_aLastData[g_Config.m_ClDummy].m_PlayerFlags != m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

    m_aLastData[g_Config.m_ClDummy].m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;

    // we freeze the input if chat or menu is activated
    if(!(m_aInputData[g_Config.m_ClDummy].m_PlayerFlags & PLAYERFLAG_PLAYING))
    {
        if(!GameClient()->m_GameInfo.m_BugDDRaceInput)
        {
            if(g_Config.m_ClDummy == 1 && (g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled))
            {
                // Menu input reset must not cancel inference, rewind the plan or
                // restart the dummy's protocol fire counter on every packet.
                auto BotState = std::move(m_aSpawnBlock[1]);
                ResetInput(1);
                m_aSpawnBlock[1] = std::move(BotState);
            }
            else
                ResetInput(g_Config.m_ClDummy);
        }

        mem_copy(pData, &m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));

        // set the target anyway though so that we can keep seeing our surroundings,
        // even if chat or menu are activated
        vec2 Pos = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
        if(g_Config.m_TcScaleMouseDistance && !GameClient()->m_Snap.m_SpecInfo.m_Active)
        {
            const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
            if(MaxDistance > 5 && MaxDistance < 1000) // Don't scale if angle bind or reduces precision
                Pos *= 1000.0f / (float)MaxDistance;
        }

        m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)Pos.x;
        m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)Pos.y;

        if(!m_aInputData[g_Config.m_ClDummy].m_TargetX && !m_aInputData[g_Config.m_ClDummy].m_TargetY)
            m_aInputData[g_Config.m_ClDummy].m_TargetX = 1;

        // Keep snapshot acknowledgements fresh while chat or menus are open.
        Send = Send || time_get() > m_LastSendTime + time_freq() / 25;
    }
    else
    {
        // ── БАЗОВАЯ УСТАНОВКА ПРИЦЕЛА ──
        vec2 Pos;
        if(g_Config.m_ClSubTickAiming && m_aMousePosOnAction[g_Config.m_ClDummy] != vec2(0.0f, 0.0f))
        {
            Pos = GameClient()->m_Controls.m_aMousePosOnAction[g_Config.m_ClDummy];
            m_aMousePosOnAction[g_Config.m_ClDummy] = vec2(0.0f, 0.0f);
        }
        else
            Pos = GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];

        m_FastInputHookAction = false;
        m_FastInputFireAction = false;

        if(g_Config.m_TcScaleMouseDistance && !GameClient()->m_Snap.m_SpecInfo.m_Active)
        {
            const int MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
            if(MaxDistance > 5 && MaxDistance < 1000) // Don't scale if angle bind or reduces precision
                Pos *= 1000.0f / (float)MaxDistance;
        }
            m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)Pos.x;
            m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)Pos.y;

        if(!m_aInputData[g_Config.m_ClDummy].m_TargetX && !m_aInputData[g_Config.m_ClDummy].m_TargetY)
            m_aInputData[g_Config.m_ClDummy].m_TargetX = 1;

        // set direction
        m_aInputData[g_Config.m_ClDummy].m_Direction = 0;
        if(m_aInputDirectionLeft[g_Config.m_ClDummy] && !m_aInputDirectionRight[g_Config.m_ClDummy])
            m_aInputData[g_Config.m_ClDummy].m_Direction = -1;
        if(!m_aInputDirectionLeft[g_Config.m_ClDummy] && m_aInputDirectionRight[g_Config.m_ClDummy])
            m_aInputData[g_Config.m_ClDummy].m_Direction = 1;

	// WFly owns both inputs. Avoid running expensive assistants whose
	// results would be replaced immediately by the paired controller.
	if(((g_Config.m_ClZzWFlyEnabled && GameClient()->m_WFlyViewActive && Client()->DummyConnected()) || GameClient()->m_SoloFlyViewActive) && !GameClient()->m_Tas.IsRunning())
	{
		m_FakeAimRenderActive = false;
		m_LaserUnfreezeAimActive = false;
		m_ZzFngDecisionValid = false;
		m_aLastData[g_Config.m_ClDummy] = m_aInputData[g_Config.m_ClDummy];
		m_LastSendTime = time_get();
		mem_copy(pData, &m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));
		return sizeof(m_aInputData[0]);
	}

	// MioClient: FNG laser assist. Optimized to prevent FPS drops.
	static bool s_aFngLaserReleasePending[NUM_DUMMIES] = {false, false};
	static int s_aFngLaserInjectedFire[NUM_DUMMIES] = {-1, -1};
	static int s_aFngLaserSwitchKeepTicks[NUM_DUMMIES] = {0, 0};
	static int s_aFngLaserScanStep[NUM_DUMMIES] = {0, 0};
	const int FngDummyIndex = g_Config.m_ClDummy;
	m_ZzFngDecisionValid = false;

        if(g_Config.m_ClZzFngTriggerLaser && FngDummyIndex == 0 && GameClient()->m_Snap.m_pLocalCharacter && !GameClient()->m_Snap.m_SpecInfo.m_Active)
        {
            int LocalId = GameClient()->m_aLocalIds[FngDummyIndex];
            if(LocalId < 0)
                LocalId = GameClient()->m_Snap.m_LocalClientId;
            if(LocalId >= 0)
            {
                const CNetObj_Character *pLocalChar = GameClient()->m_Snap.m_pLocalCharacter;
                CCharacter *pLocalPredChar = GameClient()->m_RegularPredictedWorld.GetCharacterById(LocalId);
                const bool FngServerRules = GameClient()->m_GameInfo.m_EntitiesFNG || GameClient()->m_GameInfo.m_PredictFNG || str_find_nocase(GameClient()->m_GameInfo.m_aGameType, "fng") != nullptr;
                const bool LegacyFng2Server = str_find_nocase(GameClient()->m_GameInfo.m_aGameType, "fng2") != nullptr;
                const bool AimOnFire = g_Config.m_ClMioFngMode == 1;
                const bool UseAutoAim = g_Config.m_ClMioFngMode != 2;
                const bool AutoLaser = g_Config.m_ClMioFngMode == 0;
                const bool LaserSelected = pLocalChar->m_Weapon == WEAPON_LASER;
                const bool LaserReady = !pLocalPredChar || pLocalPredChar->GetReloadTimer() <= 0;
                const bool LaserHasAmmo = LegacyFng2Server || !LaserSelected || pLocalChar->m_AmmoCount != 0;
                const bool LaserCanHit = !GameClient()->m_aClients[LocalId].m_LaserHitDisabled;
                bool SwitchRequested = false;
                bool ReleasedThisTick = false;

                if(AutoLaser && !AimOnFire && !LaserSelected && s_aFngLaserSwitchKeepTicks[FngDummyIndex] > 0)
                {
                    m_aInputData[FngDummyIndex].m_WantedWeapon = WEAPON_LASER + 1;
                    SwitchRequested = true;
                    s_aFngLaserSwitchKeepTicks[FngDummyIndex]--;
                }

                if(s_aFngLaserReleasePending[FngDummyIndex] &&
                    (m_aInputData[FngDummyIndex].m_Fire & 1) != 0 &&
                    m_aInputData[FngDummyIndex].m_Fire == s_aFngLaserInjectedFire[FngDummyIndex])
                {
                    m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                    s_aFngLaserReleasePending[FngDummyIndex] = false;
                    s_aFngLaserInjectedFire[FngDummyIndex] = -1;
                    ReleasedThisTick = true;
                }

                const vec2 LocalPos = GameClient()->m_aClients[LocalId].m_RegularPredicted.m_Pos;
                const int LocalTeam = GameClient()->m_aClients[LocalId].m_Team;
                const bool TeamPlay = GameClient()->IsTeamPlay();
                const float Reach = std::max((float)GameClient()->m_aClients[LocalId].m_Predicted.m_Tuning.m_LaserReach, 800.0f);
                const float TriggerReach = std::min(Reach, (float)std::clamp(g_Config.m_ClZzFngTriggerDistance, 1, 26) * 32.0f);
                const float HitRadius = CCharacterCore::PhysicalSize();
                const float HitRadius2 = HitRadius * HitRadius;

                vec2 Aim((float)m_aInputData[FngDummyIndex].m_TargetX, (float)m_aInputData[FngDummyIndex].m_TargetY);
                const float AimLen = length(Aim);
                const vec2 CurAim = AimLen > 0.001f ? Aim * (1.0f / AimLen) : vec2(1.0f, 0.0f);
                const bool FngPingMode = g_Config.m_ClZzFngPingMode != 0;
                const bool FngFastMode = g_Config.m_ClZzFngFastMode != 0;
                const int FngAimMode = std::clamp(g_Config.m_ClZzFngAimMode, 0, 2);
                const float TriggerHalfFov = 36.0f * (pi / 180.0f) * 0.5f;
                const float TriggerCosHalfFov = cosf(TriggerHalfFov);

                auto IsFrozen = [&](int ClientId) {
                    if(ClientId < 0 || ClientId >= MAX_CLIENTS) return false;
                    if(FngServerRules && GameClient()->m_Snap.m_aCharacters[ClientId].m_Active &&
						GameClient()->m_Snap.m_aCharacters[ClientId].m_Cur.m_Weapon == WEAPON_NINJA)
						return true;
                    if(GameClient()->m_aClients[ClientId].m_DeepFrozen || GameClient()->m_aClients[ClientId].m_LiveFrozen) return true;
                    if(GameClient()->m_aClients[ClientId].m_FreezeEnd > Client()->GameTick(FngDummyIndex)) return true;
                    return GameClient()->m_aClients[ClientId].m_Predicted.m_IsInFreeze != 0;
                };

                auto IsEnemy = [&](int ClientId) {
                    if(ClientId == LocalId || IsFrozen(ClientId)) return false;
                    const int OtherTeam = GameClient()->m_aClients[ClientId].m_Team;
                    if(OtherTeam == TEAM_SPECTATORS) return false;
                    if(!TeamPlay) return true;
                    if((LocalTeam == TEAM_RED || LocalTeam == TEAM_BLUE) && (OtherTeam == TEAM_RED || OtherTeam == TEAM_BLUE) && OtherTeam == LocalTeam) return false;
                    return true;
                };

                // OPTIMIZATION: Simple fast direct trace for Triggerbot
                auto SimpleSegmentHitEnemy = [&](const vec2 &From, const vec2 &To, float *pOutHitDist = nullptr) {
                    const vec2 Ray = To - From;
                    const float RayLen2 = dot(Ray, Ray);
                    if(RayLen2 < 0.001f) return false;
                    const float RayLen = sqrtf(RayLen2);
                    const vec2 Dir = Ray * (1.0f / RayLen);
                    float BestT = RayLen + 1.0f;
                    int BestClientId = -1;
                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId || !GameClient()->m_Snap.m_aCharacters[i].m_Active || !IsEnemy(i)) continue;
                        const vec2 TargetPos = GameClient()->m_aClients[i].m_RegularPredicted.m_Pos;
                        const float T = dot(TargetPos - From, Dir);
                        if(T < 0.0f || T > RayLen || T >= BestT) continue;
                        const vec2 Closest = From + Dir * T;
                        const vec2 Delta = TargetPos - Closest;
                        if(dot(Delta, Delta) <= HitRadius2)
                        {
                            BestT = T;
                            BestClientId = i;
                        }
                    }
                    if(pOutHitDist) *pOutHitDist = BestT;
                    return BestClientId >= 0;
                };

                // OPTIMIZATION: Lightweight bounce tracer for Auto-Aim
                auto TraceLaserForEnemy = [&](vec2 Pos, vec2 Dir, int MaxBounces, float *pOutTravel = nullptr, int *pOutBounces = nullptr) {
                    float Energy = Reach;
                    float Travel = 0.0f;
                    int Bounces = 0;
                    while(Energy > 0.0f)
                    {
                        vec2 Coltile;
                        vec2 To = Pos + Dir * Energy;
                        if(GameClient()->Collision()->IntersectLineTeleWeapon(Pos, To, &Coltile, &To) == 0 || Bounces >= MaxBounces)
                            break;

                        float HitDist = 0.0f;
                        if(SimpleSegmentHitEnemy(Pos, To, &HitDist))
                        {
                            if(pOutTravel) *pOutTravel = Travel + HitDist;
                            if(pOutBounces) *pOutBounces = Bounces;
                            return true;
                        }

                        const vec2 From = Pos;
                        Pos = To;
                        vec2 TempPos = Pos;
                        vec2 TempDir = Dir * 4.0f;
                        GameClient()->Collision()->MovePoint(&TempPos, &TempDir, 1.0f, nullptr);
                        Pos = TempPos;
                        if(length(TempDir) > 0.001f)
                            Dir = normalize(TempDir);
                        
                        const float Distance = distance(From, Pos);
                        Travel += Distance;
                        Energy -= Distance;
                        Bounces++;
                    }
                    return false;
                };

                bool TriggerFound = false;
                bool AutoFound = false;
                vec2 BestTriggerDir = CurAim;
                vec2 BestAutoDir = CurAim;
                float BestTriggerTravel = 0.0f;
                float BestAutoTravel = 0.0f;
                int BestAutoBounces = 0;
                float BestTriggerScore = 1e18f;
                float BestAutoScore = 1e18f;

                // 1. Triggerbot (Direct Aim - No heavy loops)
                if(g_Config.m_ClZzFngTriggerLaser || UseAutoAim)
                {
                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId || !GameClient()->m_Snap.m_aCharacters[i].m_Active || !IsEnemy(i)) continue;
                        const vec2 TargetPos = GameClient()->m_aClients[i].m_RegularPredicted.m_Pos;
                        vec2 To = TargetPos - LocalPos;
                        const float Dist = length(To);
                        if(Dist < 0.001f || Dist > Reach || (!UseAutoAim && Dist > TriggerReach)) continue;
                        To *= 1.0f / Dist;

                        const float AimDot = std::clamp(dot(CurAim, To), -1.0f, 1.0f);
                        if(!UseAutoAim && AimDot < TriggerCosHalfFov) continue;

                        vec2 HitPos;
                        if(GameClient()->Collision()->IntersectLine(LocalPos, TargetPos, &HitPos, nullptr) != 0) continue;

                        float HitDist = 0.0f;
                        if(!SimpleSegmentHitEnemy(LocalPos, TargetPos, &HitDist)) continue;

                        const float Angle = acosf(AimDot);
                        const float Score = Angle * 3000.0f + HitDist * 0.20f + Dist * 0.05f;
                        if(g_Config.m_ClZzFngTriggerLaser && Score < BestTriggerScore)
                        {
                            BestTriggerScore = Score;
                            BestTriggerDir = To;
                            BestTriggerTravel = HitDist;
                            TriggerFound = true;
                        }
                        if(UseAutoAim && Score < BestAutoScore)
                        {
                            BestAutoScore = Score;
                            BestAutoDir = To;
                            BestAutoTravel = HitDist;
                            BestAutoBounces = 0;
                            AutoFound = true;
                        }
                    }
                }

                // 2. Auto-Aim Bounces (Massively reduced scan resolution)
                if(UseAutoAim && !AutoFound && g_Config.m_ClZzFngAutoLaserBounce)
                {
                    const int MaxBounces = std::clamp(g_Config.m_ClZzFngAutoLaserMaxBounces, 0, 4); // Capped at 4 bounces max
                    
                    // OPTIMIZATION: Scan only 32-64 directions max per tick instead of 512
                    const int RaysPerTick = FngFastMode ? 64 : 32; 
                    const float Step = 2.0f * pi / (float)RaysPerTick;
                    const int StartIndex = s_aFngLaserScanStep[FngDummyIndex] % RaysPerTick;
                    const float StartAngle = (float)StartIndex * Step;
                    
                    for(int r = 0; r < RaysPerTick; r++)
                    {
                        const float Angle = StartAngle + (float)r * Step;
                        const vec2 ScanDir = vec2(cosf(Angle), sinf(Angle));
                        
                        float Travel = 0.0f;
                        int Bounces = 0;
                        if(TraceLaserForEnemy(LocalPos, ScanDir, MaxBounces, &Travel, &Bounces) && Bounces > 0)
                        {
                            const float AngleDiff = acosf(std::clamp(dot(CurAim, ScanDir), -1.0f, 1.0f));
                            const float Score = AngleDiff * 2600.0f + (float)Bounces * 800.0f + Travel * 0.25f;
                            if(Score < BestAutoScore)
                            {
                                BestAutoScore = Score;
                                BestAutoDir = ScanDir;
                                BestAutoTravel = Travel;
                                BestAutoBounces = Bounces;
                                AutoFound = true;
                            }
                        }
                    }
                    s_aFngLaserScanStep[FngDummyIndex] = (s_aFngLaserScanStep[FngDummyIndex] + RaysPerTick) % RaysPerTick;
                }

                if(UseAutoAim && AutoFound)
                {
                    m_ZzFngDecisionValid = true;
                    m_ZzFngDecisionTrigger = false;
                    m_ZzFngDecisionBounces = BestAutoBounces;
                    m_ZzFngDecisionStart = LocalPos;
                    m_ZzFngDecisionDir = BestAutoDir;
                    m_ZzFngDecisionTravel = BestAutoTravel;
                    m_ZzFngDecisionTick = Client()->GameTick(FngDummyIndex);
                }
                else if(g_Config.m_ClZzFngTriggerLaser && TriggerFound)
                {
                    m_ZzFngDecisionValid = true;
                    m_ZzFngDecisionTrigger = true;
                    m_ZzFngDecisionBounces = 0;
                    m_ZzFngDecisionStart = LocalPos;
                    m_ZzFngDecisionDir = BestTriggerDir;
                    m_ZzFngDecisionTravel = BestTriggerTravel;
                    m_ZzFngDecisionTick = Client()->GameTick(FngDummyIndex);
                }

                // Free keeps aiming assistance and the player's manual fire,
                // but none of the FNG branches may inject a laser shot.
                const bool CanShootNow = MioPremiumFeature(LaserSelected && LaserReady && LaserHasAmmo && LaserCanHit && !IsFrozen(LocalId));
                const bool ManualFireHeld = (m_aInputData[FngDummyIndex].m_Fire & 1) != 0;
                if(AimOnFire && ManualFireHeld && AutoFound && LaserSelected && LaserCanHit && !IsFrozen(LocalId))
                {
                    m_aInputData[FngDummyIndex].m_TargetX = (int)round_to_int(BestAutoDir.x * 1000.0f);
                    m_aInputData[FngDummyIndex].m_TargetY = (int)round_to_int(BestAutoDir.y * 1000.0f);
                    if(!m_aInputData[FngDummyIndex].m_TargetX && !m_aInputData[FngDummyIndex].m_TargetY)
                        m_aInputData[FngDummyIndex].m_TargetX = 1;
                }
                else if(AutoLaser && !AimOnFire && AutoFound && LaserCanHit && !IsFrozen(LocalId))
                {
                    m_aInputData[FngDummyIndex].m_TargetX = (int)round_to_int(BestAutoDir.x * 1000.0f);
                    m_aInputData[FngDummyIndex].m_TargetY = (int)round_to_int(BestAutoDir.y * 1000.0f);
                    if(!m_aInputData[FngDummyIndex].m_TargetX && !m_aInputData[FngDummyIndex].m_TargetY)
                        m_aInputData[FngDummyIndex].m_TargetX = 1;
                    if(!LaserSelected)
                    {
                        m_aInputData[FngDummyIndex].m_WantedWeapon = WEAPON_LASER + 1;
                        SwitchRequested = true;
                        s_aFngLaserSwitchKeepTicks[FngDummyIndex] = 4;
                    }
                    else if(CanShootNow && !ReleasedThisTick && (m_aInputData[FngDummyIndex].m_Fire & 1) == 0)
                    {
                        m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                        s_aFngLaserReleasePending[FngDummyIndex] = true;
                        s_aFngLaserInjectedFire[FngDummyIndex] = m_aInputData[FngDummyIndex].m_Fire;
                    }
                }
                else if(g_Config.m_ClZzFngTriggerLaser && !AimOnFire && TriggerFound && CanShootNow && !ReleasedThisTick && (m_aInputData[FngDummyIndex].m_Fire & 1) == 0)
                {
                    m_aInputData[FngDummyIndex].m_TargetX = (int)round_to_int(BestTriggerDir.x * 1000.0f);
                    m_aInputData[FngDummyIndex].m_TargetY = (int)round_to_int(BestTriggerDir.y * 1000.0f);
                    if(!m_aInputData[FngDummyIndex].m_TargetX && !m_aInputData[FngDummyIndex].m_TargetY)
                        m_aInputData[FngDummyIndex].m_TargetX = 1;
                    m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                    s_aFngLaserReleasePending[FngDummyIndex] = true;
                    s_aFngLaserInjectedFire[FngDummyIndex] = m_aInputData[FngDummyIndex].m_Fire;
                }
                else if(!SwitchRequested && !LaserSelected)
                {
                    s_aFngLaserSwitchKeepTicks[FngDummyIndex] = 0;
                }

                                // Auto Shoot — laser only, skip frozen, state machine
                static int s_AsPhase[NUM_DUMMIES] = {0, 0};

                if(s_AsPhase[FngDummyIndex] == 1)
                {
                    if((m_aInputData[FngDummyIndex].m_Fire & 1) != 0)
                        m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                    s_AsPhase[FngDummyIndex] = 2;
                }
                else if(s_AsPhase[FngDummyIndex] == 2)
                {
                    CCharacter *pAsR = GameClient()->m_RegularPredictedWorld.GetCharacterById(LocalId);
                    if(!pAsR || pAsR->GetReloadTimer() <= 0)
                        s_AsPhase[FngDummyIndex] = 0;
                }
                else if(MioPremiumFeature(g_Config.m_ClZzAutoShoot) && !IsFrozen(LocalId) && LaserSelected && LaserReady && LaserHasAmmo && LaserCanHit)
                {
                    int AsBestId = -1;
                    float AsBestDist = 1e18f;
                    vec2 AsBestDir = CurAim;

                    for(int i = 0; i < MAX_CLIENTS; i++)
                    {
                        if(i == LocalId || !GameClient()->m_Snap.m_aCharacters[i].m_Active) continue;
                        if(IsFrozen(i)) continue;
                        if(!IsEnemy(i)) continue;
                        const vec2 Tp = GameClient()->m_aClients[i].m_RegularPredicted.m_Pos;
                        vec2 To = Tp - LocalPos;
                        const float Dist = length(To);
                        if(Dist < 0.001f || Dist > Reach) continue;
                        To *= 1.0f / Dist;
                        vec2 Hp;
                        if(GameClient()->Collision()->IntersectLine(LocalPos, Tp, &Hp, nullptr) != 0) continue;
                        float Hd = 0.0f;
                        if(!SimpleSegmentHitEnemy(LocalPos, Tp, &Hd)) continue;
                        if(Dist < AsBestDist)
                        {
                            AsBestDist = Dist;
                            AsBestId = i;
                            AsBestDir = To;
                        }
                    }

                    if(AsBestId >= 0)
                    {
                        m_aInputData[FngDummyIndex].m_TargetX = (int)round_to_int(AsBestDir.x * 1000.0f);
                        m_aInputData[FngDummyIndex].m_TargetY = (int)round_to_int(AsBestDir.y * 1000.0f);
                        if(!m_aInputData[FngDummyIndex].m_TargetX && !m_aInputData[FngDummyIndex].m_TargetY)
                            m_aInputData[FngDummyIndex].m_TargetX = 1;
                        if((m_aInputData[FngDummyIndex].m_Fire & 1) != 0)
                            m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                        m_aInputData[FngDummyIndex].m_Fire = (m_aInputData[FngDummyIndex].m_Fire + 1) & INPUT_STATE_MASK;
                        s_AsPhase[FngDummyIndex] = 1;
                    }
                }
            }
        }
        else
        {
            s_aFngLaserReleasePending[FngDummyIndex] = false;
            s_aFngLaserInjectedFire[FngDummyIndex] = -1;
            s_aFngLaserSwitchKeepTicks[FngDummyIndex] = 0;
        }  

        // ── Anti AFK ─────────────────────────────────────────────

        static int64_t s_AfkTimer[NUM_DUMMIES] = {0, 0};
        static int s_AfkDir[NUM_DUMMIES] = {1, 1};

        if(g_Config.m_ClZzAntiAfk &&
            FngDummyIndex == 0 &&
            GameClient()->m_Snap.m_pLocalCharacter &&
            !GameClient()->m_Snap.m_SpecInfo.m_Active)
        {
            const int64_t Now = time_get();

            // Значение хранится в миллисекундах (шаг 0.001 сек): 1452 => 1.452 сек
            const int64_t Interval =
                time_freq() * g_Config.m_ClZzAntiAfkSeconds / 1000;

            if(s_AfkTimer[FngDummyIndex] == 0)
                s_AfkTimer[FngDummyIndex] = Now;

            if(Now - s_AfkTimer[FngDummyIndex] >= Interval)
            {
                s_AfkDir[FngDummyIndex] *= -1;

                // Сохраняем точный временной ритм
                s_AfkTimer[FngDummyIndex] += Interval;

                while(Now - s_AfkTimer[FngDummyIndex] >= Interval)
                    s_AfkTimer[FngDummyIndex] += Interval;
            }

            m_aInputData[FngDummyIndex].m_Direction =
                s_AfkDir[FngDummyIndex];
        }
        else
        {
            s_AfkTimer[FngDummyIndex] = 0;
            s_AfkDir[FngDummyIndex] = 1;
        }
        // dummy copy moves
	if(g_Config.m_ClDummyCopyMoves || g_Config.m_ClMioAllDummyCopy)
	{
		CNetObj_PlayerInput *pDummyInput = &GameClient()->m_DummyInput;

		// Don't copy any input to dummy when spectating others
		if(!GameClient()->m_Snap.m_SpecInfo.m_Active || GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
		{
			pDummyInput->m_Direction = m_aInputData[g_Config.m_ClDummy].m_Direction;
			pDummyInput->m_Hook = m_aInputData[g_Config.m_ClDummy].m_Hook;
			pDummyInput->m_Jump = m_aInputData[g_Config.m_ClDummy].m_Jump;
			pDummyInput->m_PlayerFlags = m_aInputData[g_Config.m_ClDummy].m_PlayerFlags;
			pDummyInput->m_TargetX = m_aInputData[g_Config.m_ClDummy].m_TargetX;
			pDummyInput->m_TargetY = m_aInputData[g_Config.m_ClDummy].m_TargetY;
			pDummyInput->m_WantedWeapon = m_aInputData[g_Config.m_ClDummy].m_WantedWeapon;

			if(!g_Config.m_ClDummyControl)
				pDummyInput->m_Fire += m_aInputData[g_Config.m_ClDummy].m_Fire - m_aLastData[g_Config.m_ClDummy].m_Fire;

			pDummyInput->m_NextWeapon += m_aInputData[g_Config.m_ClDummy].m_NextWeapon - m_aLastData[g_Config.m_ClDummy].m_NextWeapon;
			pDummyInput->m_PrevWeapon += m_aInputData[g_Config.m_ClDummy].m_PrevWeapon - m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;
		}

		m_aInputData[!g_Config.m_ClDummy] = *pDummyInput;
	}

	if(g_Config.m_ClDummyControl)
	{
		CNetObj_PlayerInput *pDummyInput = &GameClient()->m_DummyInput;
		pDummyInput->m_Jump = g_Config.m_ClDummyJump;

		if(g_Config.m_ClDummyFire)
			pDummyInput->m_Fire = g_Config.m_ClDummyFire;
		else if((pDummyInput->m_Fire & 1) != 0)
			pDummyInput->m_Fire++;

		pDummyInput->m_Hook = g_Config.m_ClDummyHook;
	}

	// stress testing
	if(g_Config.m_DbgStress)
	{
		float t = Client()->LocalTime();
		mem_zero(&m_aInputData[g_Config.m_ClDummy], sizeof(m_aInputData[0]));

		m_aInputData[g_Config.m_ClDummy].m_Direction = ((int)t / 2) & 1;
		m_aInputData[g_Config.m_ClDummy].m_Jump = ((int)t);
		m_aInputData[g_Config.m_ClDummy].m_Fire = ((int)(t * 10));
		m_aInputData[g_Config.m_ClDummy].m_Hook = ((int)(t * 2)) & 1;
		m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = ((int)t) % NUM_WEAPONS;
		m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)(std::sin(t * 3) * 100.0f);
		m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)(std::cos(t * 3) * 100.0f);
	}

    static int s_LastHammerTick[NUM_DUMMIES]={-1,-1};
    const bool QueueHammer=g_Config.m_ClMioNoHitDelay && GameClient()->m_Snap.m_pLocalCharacter &&
        GameClient()->m_Snap.m_pLocalCharacter->m_Weapon==WEAPON_HAMMER && !GameClient()->m_Tas.IsRunning() &&
        (!GameClient()->m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !GameClient()->m_GameConsole.IsActive() && !GameClient()->m_Menus.IsActive() &&
        !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive;
    auto *pHammer=GameClient()->m_GameWorld.GetCharacterById(GameClient()->m_aLocalIds[g_Config.m_ClDummy]);
    const bool HammerReady=QueueHammer && (!pHammer || (pHammer->GetReloadTimer()==0 && pHammer->m_FreezeTime==0));
    Send=MioInputActions::QueueHammerPress(m_aInputData[g_Config.m_ClDummy].m_Fire,m_aLastData[g_Config.m_ClDummy].m_Fire,
        Client()->PredGameTick(g_Config.m_ClDummy),s_LastHammerTick[g_Config.m_ClDummy],HammerReady) || Send;

	// check if we need to send input
                // check if we need to send input
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Direction != m_aLastData[g_Config.m_ClDummy].m_Direction;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Jump != m_aLastData[g_Config.m_ClDummy].m_Jump;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Fire != m_aLastData[g_Config.m_ClDummy].m_Fire;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_Hook != m_aLastData[g_Config.m_ClDummy].m_Hook;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_WantedWeapon != m_aLastData[g_Config.m_ClDummy].m_WantedWeapon;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_NextWeapon != m_aLastData[g_Config.m_ClDummy].m_NextWeapon;
        Send = Send || m_aInputData[g_Config.m_ClDummy].m_PrevWeapon != m_aLastData[g_Config.m_ClDummy].m_PrevWeapon;
        Send = Send || time_get() > m_LastSendTime + time_freq() / 25; // send at least 25 Hz

        // MioClient: while hammer assist is actively trying to hit (hammer + fire held), send at tickrate.
        if(g_Config.m_ClZzHammerAssistEnabled && GameClient()->m_Snap.m_pLocalCharacter &&
            GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_HAMMER && (m_aInputData[g_Config.m_ClDummy].m_Fire & 1))
        {
            const int TickSpeed = maximum(1, Client()->GameTickSpeed());
            Send = Send || time_get() > m_LastSendTime + time_freq() / TickSpeed;
        }
        if(g_Config.m_ClZzBalanceBot && GameClient()->m_Snap.m_pLocalCharacter)
        {
            const int TickSpeed = maximum(1, Client()->GameTickSpeed());
            Send = Send || time_get() > m_LastSendTime + time_freq() / TickSpeed;
        }
        Send = Send || (GameClient()->m_Snap.m_pLocalCharacter && GameClient()->m_Snap.m_pLocalCharacter->m_Weapon == WEAPON_NINJA && (m_aInputData[g_Config.m_ClDummy].m_Direction || m_aInputData[g_Config.m_ClDummy].m_Jump || m_aInputData[g_Config.m_ClDummy].m_Hook));
    }
	


        const CNetObj_PlayerInput OldLastData = m_aLastData[g_Config.m_ClDummy];

    // copy and return size
    m_aLastData[g_Config.m_ClDummy] = m_aInputData[g_Config.m_ClDummy];

    // Laser unfreeze silent aim — highest priority.
    if(m_LaserUnfreezeAimActive)
    {
        m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)m_LaserUnfreezeAimOffset.x;
        m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)m_LaserUnfreezeAimOffset.y;
        m_LaserUnfreezeAimActive = false;
    }

    // ── Fake Aim ──────────────────────────────────────────────
    m_FakeAimRenderActive = false;
    bool fakeActive = false;
    vec2 fakeOffset(0, 0);
    bool fakeShowForMe = false;

    bool willFire = false;
    bool hookPress = false;
    vec2 realAim = m_aMousePos[g_Config.m_ClDummy];

    static vec2 s_RobotAim = vec2(0, 0);
    static bool s_RobotInit = false;

    // Если включен Rapid Fire, мы НЕ проверяем выстрелы, иначе рапид сломает спин.
    bool checkWillFire = g_Config.m_KxFakeAim && !g_Config.m_KxRapidFire;

    if(checkWillFire)
    {
        // Detect weapon fire via 1-tick prediction.
        CGameClient *pGC = GameClient();
        if(pGC && pGC->m_Snap.m_pLocalInfo)
        {
            int LocalID = pGC->m_Snap.m_LocalClientId;
            CCharacter *pChar = pGC->m_PredictedWorld.GetCharacterById(LocalID);
            if(pChar)
            {
                int tickBefore = pChar->GetAttackTick();
                CGameWorld FutureWorld;
                FutureWorld.CopyWorld(&pGC->m_PredictedWorld);
                CCharacter *pFuture = FutureWorld.GetCharacterById(LocalID);
                if(pFuture)
                {
                    CNetObj_PlayerInput FutureInput = m_aInputData[g_Config.m_ClDummy];
                    pFuture->OnDirectInput(&FutureInput);
                    FutureWorld.m_GameTick = FutureWorld.GameTick() + 1;
                    pFuture->OnPredictedInput(&FutureInput);
                    FutureWorld.Tick();
                    if(CCharacter *pAfter = FutureWorld.GetCharacterById(LocalID))
                    {
                        if(pAfter->GetAttackTick() != tickBefore)
                            willFire = true;
                    }
                }
            }
        }
    }

    if(g_Config.m_KxFakeAim)
    {
        // Hook press edge
        static int s_LastHook = 0;
        hookPress = (m_aInputData[g_Config.m_ClDummy].m_Hook != 0 && s_LastHook == 0);
        s_LastHook = m_aInputData[g_Config.m_ClDummy].m_Hook;

        if(!s_RobotInit)
        {
            s_RobotAim = realAim;
            s_RobotInit = true;
        }
        if(willFire || hookPress)
        {
            s_RobotAim = realAim;
        }
    }

    // Fake aim generation
    if(g_Config.m_KxFakeAim)
    {
        if(willFire || hookPress)
        {
            // В тик выстрела/хука возвращаем реальный аим, чтобы выстрел ушел ровно в цель
            fakeActive = true;
            fakeOffset = realAim;
            fakeShowForMe = true;
        }
        else
        {
            int mode = g_Config.m_KxFakeAimMode;
            int speed = g_Config.m_KxFakeAimSpeed;
            if(speed < 1) speed = 1;
            if(speed > 100) speed = 100;
            constexpr float AIM_DIST = 200.0f;

            if(mode == 0) // Random
            {
                static int s_TickCounter = 0;
                static float s_RandAngle = 0.0f;
                s_TickCounter++;
                if(s_TickCounter >= speed)
                {
                    s_RandAngle = ((float)rand() / (float)RAND_MAX) * pi * 2.0f;
                    s_TickCounter = 0;
                }
                fakeOffset = vec2(cosf(s_RandAngle), sinf(s_RandAngle)) * AIM_DIST;
            }
            else if(mode == 1) // Robot
            {
                fakeOffset = s_RobotAim;
            }
            else if(mode == 3) // Lag
            {
                static int s_LagCounter = 0;
                s_LagCounter++;
                if(s_LagCounter >= speed)
                {
                    s_RobotAim = realAim;
                    s_LagCounter = 0;
                }
                fakeOffset = s_RobotAim;
            }
            else if(mode == 4) // Хаотичный спин (в разные стороны быстро)
            {
                static float s_ChaosAngle = 0.0f;
                s_ChaosAngle += (((rand() % 200) / 100.0f) - 1.0f) * (speed / 10.0f);
                fakeOffset = vec2(cosf(s_ChaosAngle), sinf(s_ChaosAngle)) * AIM_DIST;
            }
            else // Spin (mode == 2, по часовой)
            {
                static float s_SpinAngle = 0.0f;
                s_SpinAngle -= (speed / 100.0f) * 2.0f; // Минус = по часовой. Множитель 2.0 = быстро
                fakeOffset = vec2(cosf(s_SpinAngle), sinf(s_SpinAngle)) * AIM_DIST;
            }

            fakeActive = true;
            fakeShowForMe = g_Config.m_KxFakeAimShowForMe != 0;
        }
    }

    // ── Apply fake aim override ──
    if(fakeActive)
    {
        m_FakeAimRenderActive = true;
        m_FakeAimRenderOffset = fakeOffset;

        if(fakeShowForMe && !MioAimFov::PreserveHookAim(g_Config.m_ClZzAimbotEnabled, m_aInputData[g_Config.m_ClDummy].m_Hook))
        {
            m_aInputData[g_Config.m_ClDummy].m_TargetX = (int)fakeOffset.x;
            m_aInputData[g_Config.m_ClDummy].m_TargetY = (int)fakeOffset.y;
        }
    }

    // ── Rapid Fire (Полностью отдельная функция) ────────────
    if(g_Config.m_KxRapidFire && !(g_Config.m_ClMioNoHitDelay && GameClient()->m_Snap.m_pLocalCharacter && GameClient()->m_Snap.m_pLocalCharacter->m_Weapon==WEAPON_HAMMER))
    {
        static bool s_RapidToggle = false;
        bool isLmbHeld = Input()->KeyIsPressed(KEY_MOUSE_1); 
        if(isLmbHeld)
        {
            s_RapidToggle = !s_RapidToggle;
            m_aInputData[g_Config.m_ClDummy].m_Fire = s_RapidToggle ? 1 : 0;
        }
        else
        {
            s_RapidToggle = false;
        }
    }

    CNetObj_PlayerInput FinalInput = m_aInputData[g_Config.m_ClDummy];
    const bool TasInput = BotLocalOnly::Allowed(Client()) && GameClient()->m_Tas.OverrideInput(&FinalInput);
    if(!TasInput)
	    ApplyBots(&FinalInput);

    const int Conn = g_Config.m_ClDummy;
    const int Id = GameClient()->m_aLocalIds[Conn];
    const int Tick = Client()->PredGameTick(Conn);
    auto &World = GameClient()->m_PredictedWorld;
    auto *pChar = World.GetCharacterById(Id);
    const bool Ready = !TasInput && pChar && Client()->State() == IClient::STATE_ONLINE &&
        (!GameClient()->m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !GameClient()->m_Menus.IsActive() && !GameClient()->m_GameConsole.IsActive() &&
        !g_Config.m_ClZzClickGui && !g_Config.m_ClZzHudEditorActive &&
        !GameClient()->m_WFlyViewActive && !GameClient()->m_SoloFlyViewActive;
    bool MovementHook = false;
    auto &Movement = m_aMioMovement[Conn];
    if(!Ready || GameClient()->m_MioRender.PracticeActive() || FreezePrediction::Frozen(*pChar))
        Movement = {};
    else
    {
        const auto *pCore = pChar->Core();
        if(Movement.m_Id != Id || Tick < Movement.m_Tick || Tick - Movement.m_Tick > SERVER_TICK_SPEED)
        {
            Movement = {};
            Movement.m_Id = Id;
            Movement.m_LastVelocity = pCore->m_Vel;
        }
        if(Movement.m_Tick != Tick)
        {
            const vec2 Impulse = pCore->m_Vel - Movement.m_LastVelocity;
            const bool Grounded = Collision()->CheckPoint(pCore->m_Pos + vec2(-14.f, 19.f)) ||
                Collision()->CheckPoint(pCore->m_Pos + vec2(14.f, 19.f));
            if(g_Config.m_ClMioVelocity && (std::abs(Impulse.x) > 3.f ||
                (!Grounded && !m_aInputData[Conn].m_Jump && std::abs(Impulse.y) > 5.f)))
                Movement.m_BrakeUntil = Tick + (g_Config.m_ClMioVelocityMode == 0 ? 15 : 8);
            Movement.m_LastVelocity = pCore->m_Vel;
            Movement.m_Tick = Tick;
        }
        const bool Braking = g_Config.m_ClMioVelocity && Tick < Movement.m_BrakeUntil;
        const bool ManualHook = m_aInputData[Conn].m_Hook || FinalInput.m_Hook;
        if(Braking && (g_Config.m_ClMioVelocityMode == 0 || m_aInputData[Conn].m_Direction == 0))
        {
            if(std::abs(pCore->m_Vel.x) > .5f)
                FinalInput.m_Direction = pCore->m_Vel.x > 0 ? -1 : 1;
        }
        if(!ManualHook && Braking && Tick % 12 < 5)
        {
            vec2 BestAim(0, 0);
            float BestDistance = float(pCore->m_Tuning.m_HookLength);
            for(int i = 0; i < 24; ++i)
            {
                const vec2 Dir = direction(i * 2.f * pi / 24.f);
                if(Braking && dot(Dir, pCore->m_Vel) > 0.f) continue;
                vec2 Hit, Before;
                const int Tile = Collision()->IntersectLine(pCore->m_Pos, pCore->m_Pos + Dir * BestDistance, &Hit, &Before);
                if(Tile != TILE_SOLID) continue;
                const float Dist = distance(pCore->m_Pos, Hit);
                if(Dist < 32.f || Dist >= BestDistance) continue;
                BestDistance = Dist;
                BestAim = Hit - pCore->m_Pos;
            }
            if(length(BestAim) > 0.f)
            {
                FinalInput.m_TargetX = int(BestAim.x);
                FinalInput.m_TargetY = int(BestAim.y);
                FinalInput.m_Hook = 1;
                MovementHook = true;
            }
        }
        const bool GroundedForSprint = Collision()->CheckPoint(pCore->m_Pos + vec2(-14.f, 19.f)) ||
            Collision()->CheckPoint(pCore->m_Pos + vec2(14.f, 19.f));
        // Prefer traversal hooks over Sprint; never replace a manual action.
        const bool CanTraverse=!Braking && !ManualHook && !FinalInput.m_Hook &&
            !FinalInput.m_Jump && !(FinalInput.m_Fire&1);
        const bool StepOn=g_Config.m_ClMioStep && FinalInput.m_Direction;
        const bool FallOn=g_Config.m_ClMioFastFall && !GroundedForSprint && pCore->m_Vel.y>0.f;
        if(!CanTraverse || (Movement.m_TraversalKind==1 && (!StepOn || FinalInput.m_Direction!=Movement.m_TraversalDirection)) ||
            (Movement.m_TraversalKind==2 && !FallOn) || pCore->HookedPlayer()>=0)
            Movement.m_TraversalUntil=-1;
        if(CanTraverse && Tick>=Movement.m_NextTraversal && Tick>=Movement.m_TraversalUntil && pCore->m_HookState==HOOK_IDLE)
        {
            Movement.m_NextTraversal=Tick+6;
            vec2 Aim;
            MioTraversal::SStepPlan Plan;
            const bool Step=StepOn && MioTraversal::PlanStep(World,Id,FinalInput,Plan);
            if(Step) Aim=Plan.m_Aim;
            const bool Fall=!Step && FallOn && MioTraversal::Find(World,Id,FinalInput,false,1,Aim);
            if(Step || Fall)
            {
                Movement.m_TraversalKind=Step?1:2;
                Movement.m_TraversalAim=Aim;
                Movement.m_TraversalDirection=FinalInput.m_Direction;
                Movement.m_TraversalLandingY=Step?Plan.m_LandingY:0;
                Movement.m_TraversalUntil=Tick+(Step?Plan.m_HookTicks:6);
                Movement.m_NextTraversal=Tick+(Step?30:8);
            }
        }
        if(Movement.m_TraversalKind==1 && pCore->m_Pos.y<=Movement.m_TraversalLandingY+1.f)
            Movement.m_TraversalUntil=-1;
        if(CanTraverse && Tick<Movement.m_TraversalUntil)
        {
            FinalInput.m_TargetX=round_to_int(Movement.m_TraversalAim.x);
            FinalInput.m_TargetY=round_to_int(Movement.m_TraversalAim.y);
            FinalInput.m_Hook=1;
            MovementHook=true;
        }
        const int UserDirection = m_aInputData[Conn].m_Direction;
        const int PreviousStop = Movement.m_EmittedStop;
        Movement.m_EmittedStop = 0;
        const bool Moving = m_aInputDirectionLeft[Conn] || m_aInputDirectionRight[Conn];
        if(!g_Config.m_ClMioFastStop || Moving || FinalInput.m_Direction != 0)
            Movement.m_StopDirection = 0;
        else
        {
            const float Speed = pCore->m_Vel.x;
            if(Movement.m_LastManualDirection * Speed >= 0.75f * float(pCore->m_Tuning.m_GroundControlSpeed))
                Movement.m_StopDirection = -Movement.m_LastManualDirection;
            const float Accel = pChar->IsGrounded() ? pCore->m_Tuning.m_GroundControlAccel : pCore->m_Tuning.m_AirControlAccel;
            if(-Movement.m_StopDirection * Speed < Accel || Accel <= 0.f)
                Movement.m_StopDirection = 0;
            const float Friction = pChar->IsGrounded() ? pCore->m_Tuning.m_GroundFriction : pCore->m_Tuning.m_AirFriction;
            if(Movement.m_StopDirection && std::abs(Speed) - Accel < std::abs(Speed * Friction))
            {
                Movement.m_EmittedStop = Movement.m_StopDirection;
                FinalInput.m_Direction = Movement.m_EmittedStop;
            }
        }
        Movement.m_LastManualDirection = g_Config.m_ClMioFastStop ? m_aInputDirectionRight[Conn] - m_aInputDirectionLeft[Conn] : 0;
        Send |= PreviousStop != Movement.m_EmittedStop;
        const bool CanSprint = g_Config.m_ClMioSprint && g_Config.m_ClMioSprintHook && !Braking && !ManualHook && !FinalInput.m_Hook &&
            !(FinalInput.m_Fire & 1) && !FinalInput.m_Jump && GroundedForSprint && UserDirection != 0;
        if(!CanSprint || Movement.m_SprintAim.x * UserDirection <= 0.f || std::abs(pCore->m_Vel.x) > float(pCore->m_Tuning.m_GroundControlSpeed)*1.4f)
            Movement.m_SprintUntil = -1;
        if(CanSprint && pCore->m_HookState == HOOK_IDLE && Tick >= Movement.m_NextSprint && std::abs(pCore->m_Vel.x) <= float(pCore->m_Tuning.m_GroundControlSpeed)*1.3f &&
            pCore->m_Vel.x * UserDirection >= 0.f)
        {
            Movement.m_NextSprint = Tick + 12;
            vec2 Best(0, 0);
            float BestDistance = std::min(240.f, float(pCore->m_Tuning.m_HookLength));
            for(int i = 0; i < 3; ++i)
            {
                const float Degrees=MioSprint::AngleDegrees(UserDirection,i);
                const vec2 Dir=direction(Degrees*pi/180.f);
                vec2 Hit, Before;
                const int Tile = Collision()->IntersectLine(pCore->m_Pos, pCore->m_Pos + Dir * BestDistance, &Hit, &Before);
                if(Tile != TILE_SOLID) continue;
                const float Dist = distance(pCore->m_Pos, Hit);
                if(Dist >= 42.f && Dist < BestDistance)
                { Best = Hit - pCore->m_Pos; BestDistance = Dist; }
            }
            if(length(Best) > 0.f)
            {
                Movement.m_SprintAim = normalize(Best)*1000.f;
                Movement.m_SprintUntil = Tick + 5;
            }
        }
        if(CanSprint && Tick < Movement.m_SprintUntil)
        {
            FinalInput.m_TargetX = int(Movement.m_SprintAim.x);
            FinalInput.m_TargetY = int(Movement.m_SprintAim.y);
            FinalInput.m_Hook = 1;
            MovementHook = true;
        }
        if(g_Config.m_ClMioNoJumpDelay && m_aInputData[Conn].m_Jump)
        {
            // Release the jump edge once when grounded with a consumed jump.
            const bool Grounded = Collision()->CheckPoint(pCore->m_Pos + vec2(-14.f, 19.f)) ||
                Collision()->CheckPoint(pCore->m_Pos + vec2(14.f, 19.f));
            if(Grounded && (pCore->m_Jumped & 1) && !Movement.m_JumpReleased)
            {
                FinalInput.m_Jump = 0;
                Movement.m_JumpReleased = true;
            }
            else FinalInput.m_Jump = 1;
            if(!(pCore->m_Jumped & 1)) Movement.m_JumpReleased = false;
        }
        else Movement.m_JumpReleased = false;
    }
    bool GhostControlled = false;
    if(Ready && g_Config.m_ClMioGhostMove)
    {
        GhostControlled = MioGhostMove::Apply(World, Id, Tick, FinalInput,
            {g_Config.m_ClMioGhostTarget, g_Config.m_ClMioGhostRange, g_Config.m_ClMioGhostRelease});
        Send |= GhostControlled;
    }
    auto &Combo = m_aMiddleCombo[Conn];
    bool ComboControlled = Combo.m_Stage >= 0;
    const bool Down = Input()->KeyIsPressed(KEY_MOUSE_3);
    const bool Pressed = Combo.m_Pressed; Combo.m_Pressed = false;
    if(!Ready || !g_Config.m_ClMioMiddleClick || FreezePrediction::Frozen(*pChar))
    {
        if(Combo.m_Stage >= 0) { FinalInput.m_Fire = (Combo.m_Fire + (Combo.m_Fire & 1)) & INPUT_STATE_MASK; Send = true; }
        Combo = {}; Combo.m_Down = Down;
    }
    else
    {
        if((Pressed || (Down && !Combo.m_Down)) && Combo.m_Stage < 0)
        {
            ComboControlled = true;
            Combo.m_Stage = 0; Combo.m_Start = Tick; Combo.m_LastTick = -1;
            Combo.m_LastShot = -1; Combo.m_Fire = FinalInput.m_Fire;
        }
        Combo.m_Down = Down;
        if(Combo.m_Stage >= 0)
        {
            if(Combo.m_LastTick != Tick)
            {
                Combo.m_LastTick = Tick;
                auto Out = FinalInput;
                Out.m_Fire = (Combo.m_Fire + (Combo.m_Fire & 1)) & INPUT_STATE_MASK;
                const int Weapon = Combo.m_Stage == 0 ? g_Config.m_ClMioMiddleFirst : g_Config.m_ClMioMiddleSecond;
                if(Tick - Combo.m_Start > 150 || !pChar->Core()->m_aWeapons[Weapon].m_Got || pChar->Core()->m_aWeapons[Weapon].m_Ammo == 0)
                    Combo.m_Stage = -1;
                else if(Combo.m_LastShot >= 0)
                {
                    // Advance only after prediction confirms the shot, then honor the requested gap.
                    if(pChar->GetAttackTick() != Combo.m_ShotAttack && Tick - Combo.m_LastShot >= g_Config.m_ClMioMiddleDelay)
                    { ++Combo.m_Stage; Combo.m_LastShot = -1; if(Combo.m_Stage > 1) Combo.m_Stage = -1; }
                }
                else
                {
                    Out.m_WantedWeapon = Weapon + 1;
                    if(pChar->GetActiveWeapon() == Weapon && pChar->GetReloadTimer() == 0)
                    {
                        Out.m_Fire = (Out.m_Fire + 1) & INPUT_STATE_MASK;
                        Combo.m_LastShot = Tick; Combo.m_ShotAttack = pChar->GetAttackTick();
                    }
                }
                Combo.m_Fire = Out.m_Fire; Combo.m_Output = Out;
            }
            FinalInput.m_WantedWeapon = Combo.m_Output.m_WantedWeapon;
            FinalInput.m_Fire = Combo.m_Output.m_Fire;
            Send = true;
        }
    }
    if(ComboControlled)
    {
        // Preserve the protocol edge counter after injected shots and cancellation.
        m_aInputData[Conn].m_Fire = m_aLastData[Conn].m_Fire = FinalInput.m_Fire;
        m_aInputData[Conn].m_WantedWeapon = FinalInput.m_WantedWeapon;
    }
    auto &MultiCombat=m_aMultiCombat[Conn];
    const bool MultiReady=g_Config.m_ClMioMultiTask && Ready && !FreezePrediction::Frozen(*pChar) && pChar->GetActiveWeapon()!=WEAPON_NINJA && !GhostControlled && !ComboControlled &&
        Input()->KeyIsPressed(KEY_MOUSE_1) && Input()->KeyIsPressed(KEY_MOUSE_2) &&
        !Input()->KeyIsPressed(KEY_1) && !Input()->KeyIsPressed(KEY_2) && !Input()->KeyIsPressed(KEY_3) &&
        !Input()->KeyIsPressed(KEY_4) && !Input()->KeyIsPressed(KEY_5);
    int Ranged=MultiCombat.m_Active?MultiCombat.m_Ranged:(pChar?pChar->GetActiveWeapon():WEAPON_GUN);
    if(pChar && (Ranged<=WEAPON_HAMMER || Ranged>=WEAPON_NINJA || !pChar->Core()->m_aWeapons[Ranged].m_Got))
    {
        Ranged=WEAPON_GUN;
        for(int W:{WEAPON_LASER,WEAPON_SHOTGUN,WEAPON_GRENADE,WEAPON_GUN})
            if(pChar->Core()->m_aWeapons[W].m_Got && pChar->Core()->m_aWeapons[W].m_Ammo!=0) { Ranged=W; break; }
    }
    const bool HadMulti=MultiCombat.m_Active;
    if(MultiCombat.Update(MultiReady,Tick,OldLastData.m_Fire,pChar?pChar->GetActiveWeapon():0,pChar?pChar->GetAttackTick():0,
        pChar?pChar->GetReloadTimer():0,Ranged,pChar && pChar->Core()->m_aWeapons[WEAPON_HAMMER].m_Got,
        pChar && pChar->Core()->m_aWeapons[Ranged].m_Got && pChar->Core()->m_aWeapons[Ranged].m_Ammo!=0,
        FinalInput.m_WantedWeapon,FinalInput.m_Fire))
    {
        m_aInputData[Conn].m_Fire=m_aLastData[Conn].m_Fire=FinalInput.m_Fire;
        ComboControlled=true; Send=true;
    }
    else if(HadMulti)
    {
        const bool Held=Input()->KeyIsPressed(KEY_MOUSE_1);
        if(bool(FinalInput.m_Fire&1)!=Held) FinalInput.m_Fire=(FinalInput.m_Fire+1)&INPUT_STATE_MASK;
        m_aInputData[Conn].m_Fire=m_aLastData[Conn].m_Fire=FinalInput.m_Fire;
    }
    // Mio: Null avoid - the survival engine has the last say on the input
    // that is actually sent out (never while spectating or under the TAS).
    if(!TasInput && !GameClient()->m_Snap.m_SpecInfo.m_Active &&
        (m_aInputData[g_Config.m_ClDummy].m_PlayerFlags & PLAYERFLAG_PLAYING))
    {
        GameClient()->m_GodMode.OverrideInput(&FinalInput, g_Config.m_ClDummy);
        GameClient()->m_GodMode.FilterAutonomousJump(&FinalInput);
    }
    m_LastSendTime = time_get();
    mem_copy(pData, &FinalInput, sizeof(FinalInput));

    if(fakeActive && !fakeShowForMe && !TasInput && !GhostControlled && !ComboControlled && !MovementHook &&
        !MioAimFov::PreserveHookAim(g_Config.m_ClZzAimbotEnabled, FinalInput.m_Hook))
    {
        CNetObj_PlayerInput *pSend = (CNetObj_PlayerInput *)pData;
        pSend->m_TargetX = (int)fakeOffset.x;
        pSend->m_TargetY = (int)fakeOffset.y;
    }

    return sizeof(m_aInputData[0]);
}

void CControls::ApplyBots(CNetObj_PlayerInput *pInput)
{
	if(!BotLocalOnly::Allowed(Client()))
		return;

	// AutoUnfreezeBot: only interferes when a freeze is coming or after an unfreeze
	GameClient()->m_AutoUnfreeze.OverrideInput(pInput);
}

void CControls::ApplyMioAssists(CNetObj_PlayerInput *pInput)
{
	const int Connection = g_Config.m_ClDummy;
	if(!SpawnBlockEnabled() && !MioPremiumFeature(g_Config.m_ClMioAutoHoldJump) && !g_MioBots.m_EdgeBlock &&
		!g_MioBots.m_AutoRehook && !MioPremiumFeature(g_Config.m_ClMioAutoDrag) && !m_aAutoDragHeld[Connection])
	{
		m_aAutoDragTarget[Connection] = -1;
		m_aAutoDragBotHook[Connection] = 0;
		m_aHoldJumpUntil[Connection] = 0;
		m_aAssistTick[Connection] = -1;
		m_aRehook[Connection] = {};
		return;
	}
	auto &World = GameClient()->m_RegularPredictedWorld;
	const int Id = GameClient()->m_aLocalIds[Connection];
	auto *pLocal = World.GetCharacterById(Id);
	// Selected AI dummies keep running while their owner uses menus or chat.
	// Their own generated hook is not a manual-override signal.
	if(Connection == 1 && (g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled) && pLocal &&
		!GameClient()->m_Tas.ControlsConnection(Connection) && !GameClient()->m_MioRender.PracticeActive() &&
		!GameClient()->MioFlyActive() && SpawnBlockEnabled() && SpawnBlockInput(Connection, pInput, nullptr))
		return;
	if(!pLocal || GameClient()->m_Snap.m_SpecInfo.m_Active ||
		GameClient()->m_Menus.IsActive() || (GameClient()->m_Chat.IsActive() && !g_Config.m_ClMioMultiTask) || GameClient()->m_GameConsole.IsActive() ||
		GameClient()->m_Tas.ControlsConnection(Connection) || GameClient()->m_MioRender.PracticeActive() ||
		GameClient()->MioFlyActive())
	{
		m_aAutoDragTarget[Connection] = -1;
		m_aAutoDragBotHook[Connection] = 0;
		m_aHoldJumpUntil[Connection] = 0;
		m_aAssistTick[Connection] = -1;
		m_aRehook[Connection] = {};
		return;
	}
	// Spawn Block (Combat): full bot takeover of this tee — infinite hooking of other tees
	// (never our own), fast a/d strafe, freeze avoidance, aimbot, hammer hits, edge safety.
	if(SpawnBlockEnabled() && SpawnBlockInput(Connection, pInput, &m_aInputData[Connection]))
		return;
	const auto *pCore = pLocal->Core();
	const int Tick = Client()->PredGameTick(Connection);
	const vec2 Position = pCore->m_Pos, Velocity = pCore->m_Vel;
	if(m_aAssistTick[Connection] != Tick)
	{
		const int Elapsed = Tick - m_aAssistTick[Connection];
		const vec2 Impulse = Velocity - m_aAssistVelocity[Connection];
		const float Accel = pLocal->IsGrounded() ? float(pCore->m_Tuning.m_GroundControlAccel) : float(pCore->m_Tuning.m_AirControlAccel);
		bool Knocked = Elapsed > 0 && Elapsed <= 3 &&
			       (std::abs(Impulse.x) > Accel * Elapsed + 1.5f ||
				       Impulse.y > float(pCore->m_Tuning.m_Gravity) * Elapsed + 1.5f ||
				       (Impulse.y < -1.5f && !pInput->m_Jump));
		// A nearby hammer swing is visible before its impulse reaches our snapshot.
		for(int Other = 0; MioPremiumFeature(g_Config.m_ClMioAutoHoldJump) && !Knocked && Other < MAX_CLIENTS; ++Other)
		{
			const auto &Snap = GameClient()->m_Snap.m_aCharacters[Other];
			if(Other == Id || !Snap.m_Active || Snap.m_Cur.m_Weapon != WEAPON_HAMMER ||
				Snap.m_Cur.m_AttackTick < Client()->GameTick(Connection) - 3)
				continue;
			const auto *pOther = World.GetCharacterById(Other);
			Knocked = pOther && pLocal->CanCollide(Other) && distance(Position, pOther->Core()->m_Pos) < 90.f;
		}
		if(MioPremiumFeature(g_Config.m_ClMioAutoHoldJump) && Knocked)
		{
			bool Danger = FreezePrediction::Frozen(*pLocal);
			// Run native tiles/collision on a private world only after a knockback.
			// No speculative movement is ever written to the live character.
			CGameWorld Check;
			Check.CopyWorldClean(&World);
			Check.m_WorldConfig.m_PredictEvents = false;
			Check.m_WorldConfig.m_PredictFreeze = true;
			Check.m_WorldConfig.m_PredictTiles = true;
			Check.m_PredictedEvents.clear();
			auto Probe = *pInput;
			Probe.m_Fire = (Probe.m_Fire + (Probe.m_Fire & 1)) & INPUT_STATE_MASK;
			for(int Step = 0; !Danger && Step < 10; ++Step)
			{
				auto *pChar = Check.GetCharacterById(Id);
				if(!pChar)
					break;
				const vec2 Before = pChar->Core()->m_Pos;
				pChar->OnDirectInput(&Probe);
				++Check.m_GameTick;
				pChar->OnPredictedInput(&Probe);
				Check.Tick();
				pChar = Check.GetCharacterById(Id);
				Danger = !pChar || FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(Check, Id, Before, pChar->Core()->m_Pos);
			}
			if(Danger)
			{
				m_aHoldJumpUntil[Connection] = Tick + g_Config.m_ClMioHoldJumpTicks;
				m_aHoldJumpDirection[Connection] = Velocity.x > .25f ? -1 : Velocity.x < -.25f ? 1 :
														 0;
			}
		}
		m_aAssistTick[Connection] = Tick;
		m_aAssistVelocity[Connection] = Velocity;
	}
	if(!MioPremiumFeature(g_Config.m_ClMioAutoHoldJump))
		m_aHoldJumpUntil[Connection] = 0;
	if(Tick < m_aHoldJumpUntil[Connection])
	{
		pInput->m_Jump = 1;
		const int Brake = m_aHoldJumpDirection[Connection];
		if((Brake < 0 && Velocity.x > .25f) || (Brake > 0 && Velocity.x < -.25f))
			pInput->m_Direction = Brake;
		else
			pInput->m_Direction = 0;
	}

	// Edge Block reserves a spatial gap and countersteers when neutral friction would slide off.
	if(g_MioBots.m_EdgeBlock && pLocal->IsGrounded() &&
		!(pInput->m_Jump & 1) && pCore->m_HookState != HOOK_FLYING && pCore->m_HookState != HOOK_GRABBED &&
		!FreezePrediction::Frozen(*pLocal))
	{
		pInput->m_Direction = MioEdgeBlockDirection(World, Id, *pInput, g_Config.m_ClMioEdgeBlockDistance * 32.f / 100.f);
	}

	// Remember only a hook actually attached to a tee. A wall or a new manual
	// hook cancels the automatic attempt; repeated sends cannot consume release ticks.
	auto &Rehook = m_aRehook[Connection];
	if(Rehook.m_ClientId != Id || Tick < Rehook.m_Tick)
		Rehook = {};
	Rehook.m_ClientId = Id;
	const bool UserHook = (m_aInputData[Connection].m_Hook & 1) != 0;
	if(!g_MioBots.m_AutoRehook || FreezePrediction::Frozen(*pLocal))
		Rehook = {};
	else
	{
		if(UserHook && !Rehook.m_UserHook)
		{
			Rehook.m_ManualReset = Rehook.m_Active;
            Rehook.m_Done = false;
			Rehook.m_Target = -1;
		}
		if(UserHook && Rehook.m_ManualReset)
		{
			Rehook.m_Active = false;
			Rehook.m_UserHook = true;
			Rehook.m_Tick = -1;
			if(pCore->m_HookState != HOOK_IDLE)
			{
				pInput->m_Hook = 0;
				return;
			}
			Rehook.m_ManualReset = false;
		}
		if(UserHook && !Rehook.m_Active && pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() >= 0)
			Rehook.m_Target = pCore->HookedPlayer();
		if(g_Config.m_ClMioRehookOnRelease && !Rehook.m_Active && Rehook.m_UserHook && !UserHook && Rehook.m_Target >= 0)
		{
			Rehook.m_Active = true;
            Rehook.m_Done = false;
            Rehook.m_Retries = 0;
            Rehook.m_Missed = false;
			Rehook.m_ReleaseTick = Tick;
			Rehook.m_Expires = Tick + SERVER_TICK_SPEED * g_Config.m_ClMioRehookTimeout;
		}
        const bool MissedManual = pCore->m_HookState == HOOK_RETRACTED ||
            (pCore->m_HookState >= HOOK_RETRACT_START && pCore->m_HookState <= HOOK_RETRACT_END) ||
            (pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() < 0);
        if(UserHook && !Rehook.m_Active && !Rehook.m_Done && MissedManual && g_Config.m_ClMioRehookOnMiss && g_Config.m_ClMioRehookAttempts > 0)
        {
            vec2 Aim(m_aInputData[Connection].m_TargetX, m_aInputData[Connection].m_TargetY);
            if(length(Aim) > .01f) Aim = normalize(Aim);
            float Best = 65.f;
            Rehook.m_Target = -1;
            for(int Other = 0; Other < MAX_CLIENTS; ++Other)
            {
                auto *pOther = World.GetCharacterById(Other);
                if(Other == Id || !pOther || !pLocal->CanCollide(Other)) continue;
                const vec2 Delta = pOther->Core()->m_Pos - Position;
                const float Along = dot(Delta, Aim);
                const float Side = std::abs(Delta.x * Aim.y - Delta.y * Aim.x);
                if(Along <= 0 || Along > float(pCore->m_Tuning.m_HookLength) || Side >= Best ||
                    GameClient()->Collision()->IntersectLineTeleHook(Position, pOther->Core()->m_Pos, nullptr, nullptr)) continue;
                Best = Side;
                Rehook.m_Target = Other;
            }
            if(Rehook.m_Target >= 0)
            {
                Rehook.m_Active = true;
                Rehook.m_Retries = 1;
                Rehook.m_Missed = true;
                Rehook.m_ReleaseTick = Tick + g_Config.m_ClMioRehookDelay - 1;
                Rehook.m_Expires = Tick + SERVER_TICK_SPEED * g_Config.m_ClMioRehookTimeout;
            }
        }
        const bool UserFire = (m_aInputData[Connection].m_Fire & 1) != 0;
        if(UserFire && !g_Config.m_ClMioRehookAfterFire)
        {
            if(Rehook.m_Active) pInput->m_Hook = 0;
            Rehook.m_Active = false;
            Rehook.m_Done = true;
        }
        Rehook.m_UserFire = UserFire;
		Rehook.m_UserHook = UserHook;
		auto *pTarget = World.GetCharacterById(Rehook.m_Target);
		if(Rehook.m_Active && (Tick > Rehook.m_Expires || !pTarget || !pCore->m_Tuning.m_PlayerHooking || pCore->m_HookHitDisabled || !pLocal->CanCollide(Rehook.m_Target) ||
					      distance(Position, pTarget->Core()->m_Pos) > float(pCore->m_Tuning.m_HookLength) + 28.f))
		{
            Rehook.m_Active = false;
            Rehook.m_Done = true;
        }
		if(Rehook.m_Active && pTarget)
		{
			if(Rehook.m_Tick == Tick)
			{
				pInput->m_TargetX = Rehook.m_AimX;
				pInput->m_TargetY = Rehook.m_AimY;
				pInput->m_Hook = Rehook.m_Hook;
				return;
			}
            const bool Miss = pCore->m_HookState == HOOK_RETRACTED ||
                (pCore->m_HookState >= HOOK_RETRACT_START && pCore->m_HookState <= HOOK_RETRACT_END) ||
                (pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() != Rehook.m_Target);
            if(!Rehook.UpdateRetry(Miss, pCore->m_HookState == HOOK_IDLE, Tick,
                g_Config.m_ClMioRehookDelay, g_Config.m_ClMioRehookAttempts))
            {
                Rehook.m_Active = false;
                pInput->m_Hook = 0;
                return;
            }
			vec2 Aim = pTarget->Core()->m_Pos - Position;
			const float Flight = length(Aim) / std::max(1.f, float(pCore->m_Tuning.m_HookFireSpeed));
			Aim += pTarget->Core()->m_Vel * std::clamp(Flight, 0.f, 8.f);
			if(length(Aim) > .01f && !GameClient()->Collision()->IntersectLineTeleHook(Position, Position + Aim, nullptr, nullptr))
			{
				Aim = normalize(Aim) * 1000.f;
				pInput->m_TargetX = round_to_int(Aim.x);
				pInput->m_TargetY = round_to_int(Aim.y);
				pInput->m_Hook = Tick > Rehook.m_ReleaseTick && (pCore->m_HookState == HOOK_IDLE || pCore->m_HookState == HOOK_FLYING ||
											(pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() == Rehook.m_Target));
				if(pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() == Rehook.m_Target)
					Rehook.m_Expires = Tick + SERVER_TICK_SPEED * g_Config.m_ClMioRehookTimeout;
			}
			else
				pInput->m_Hook = 0;
			Rehook.m_Tick = Tick;
			Rehook.m_AimX = pInput->m_TargetX;
			Rehook.m_AimY = pInput->m_TargetY;
			Rehook.m_Hook = pInput->m_Hook;
			return;
		}
	}

	if(!MioPremiumFeature(g_Config.m_ClMioAutoDrag || m_aAutoDragHeld[Connection]) ||
		!pCore->m_Tuning.m_PlayerHooking || pCore->m_HookHitDisabled)
	{
		m_aAutoDragTarget[Connection] = -1;
		m_aAutoDragBotHook[Connection] = 0;
		return;
	}

	// The bot only hooks in the gaps between the user's own hooks: while the hook key is
	// held, manual play always wins and the bot hands the hook back with a clean 1-tick
	// release so the user's next hook fires instantly with their own aim.
	if(m_aInputData[Connection].m_Hook)
	{
		if(m_aAutoDragBotHook[Connection])
		{
			pInput->m_Hook = 0;
			m_aAutoDragBotHook[Connection] = 0;
			m_aAutoDragTarget[Connection] = -1;
		}
		return;
	}
	const bool HookBusy = pCore->m_HookState == HOOK_FLYING || pCore->m_HookState == HOOK_GRABBED ||
				      (pCore->m_HookState >= HOOK_RETRACT_START && pCore->m_HookState < HOOK_RETRACT_END);
	if(HookBusy && !m_aAutoDragBotHook[Connection])
	{
		// a user-initiated hook is still in the air: never steal or block it
		m_aAutoDragTarget[Connection] = -1;
		return;
	}
    if(m_aAutoDragBotHook[Connection])
    {
        auto *pTarget=World.GetCharacterById(m_aAutoDragTarget[Connection]);
        if(pTarget && MioAutoDrag::InBodyZone(Position,Velocity,pTarget->Core()->m_Pos,pTarget->Core()->m_Vel,g_Config.m_ClMioAutoDragDeadzone))
        {
            pInput->m_Hook=0;
            m_aAutoDragBotHook[Connection]=0;
            m_aAutoDragTarget[Connection]=-1;
            return;
        }
    }
	const float Reach = std::min(float(g_Config.m_ClMioAutoDragRange), float(pCore->m_Tuning.m_HookLength));
	vec2 Cursor = m_aMousePos[Connection];
	if(length(Cursor) < .01f)
		Cursor = vec2(1, 0);
	const vec2 Aim = normalize(Cursor);
	const float CosFov = std::cos(g_Config.m_ClMioAutoDragFov * pi / 360.f);
	int BestId = -1;
	float BestScore = 1e30f;
	vec2 BestDirection(1, 0);
	for(int Other = 0; Other < MAX_CLIENTS; ++Other)
	{
		auto *pOther = World.GetCharacterById(Other);
		if(Other == Id || !pOther || !GameClient()->m_Snap.m_aCharacters[Other].m_Active ||
			!pLocal->CanCollide(Other) || GameClient()->IsOtherTeam(Other))
			continue;
		const vec2 Delta = pOther->Core()->m_Pos - Position;
		const float Dist = length(Delta);
		const bool Attached = pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() == Other;
        if(MioAutoDrag::InBodyZone(Position,Velocity,pOther->Core()->m_Pos,pOther->Core()->m_Vel,g_Config.m_ClMioAutoDragDeadzone)) continue;
		if(!Attached && (Dist < .01f || Dist > Reach))
			continue;
		const float Alignment = Dist > .01f ? dot(Aim, Delta / Dist) : 1.f;
		if(!Attached && Other != m_aAutoDragTarget[Connection] && Alignment < CosFov)
			continue;
		const float Score = Attached ? -1e6f : Other == m_aAutoDragTarget[Connection] ? -1e5f :
												(1.f - Alignment) * 1000.f + Dist;
		if(Score >= BestScore)
			continue;
		vec2 Direction = Dist > .01f ? Delta / Dist : Aim;
		if(!Attached)
		{
			const float MinAlignment = Other == m_aAutoDragTarget[Connection] ? -1.f : CosFov;
			if(!MioAutoDrag::FindAim(World, Id, Other, Reach, Aim, MinAlignment, Direction))
				continue;
		}
		if(Score < BestScore)
		{
			BestScore = Score;
			BestId = Other;
			BestDirection = Direction;
		}
	}
	m_aAutoDragTarget[Connection] = BestId;
	if(BestId < 0)
	{
        if(m_aAutoDragBotHook[Connection]) pInput->m_Hook=0;
		m_aAutoDragBotHook[Connection] = 0;
		return;
	}
	m_aAutoDragBotHook[Connection] = 1;
	const vec2 Delta = BestDirection * 1000.f;
	pInput->m_TargetX = round_to_int(Delta.x);
	pInput->m_TargetY = round_to_int(Delta.y);
	// Bot-owned hook cycle: release for one tick while retracting so the hook goes idle and
	// can re-fire, hold it in every other state (flying / grabbed = dragging the tee).
	pInput->m_Hook = !(pCore->m_HookState >= HOOK_RETRACT_START && pCore->m_HookState < HOOK_RETRACT_END) &&
			 pCore->m_HookState != HOOK_RETRACTED &&
			 !(pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() != BestId);
}

void CControls::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
		return;

	if(g_Config.m_ClAutoswitchWeaponsOutOfAmmo && !GameClient()->m_GameInfo.m_UnlimitedAmmo && GameClient()->m_Snap.m_pLocalCharacter)
	{
		// Keep track of ammo count, we know weapon ammo only when we switch to that weapon, this is tracked on server and protocol does not track that
		m_aAmmoCount[maximum(0, GameClient()->m_Snap.m_pLocalCharacter->m_Weapon % NUM_WEAPONS)] = GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount;
		// Autoswitch weapon if we're out of ammo
		if(m_aInputData[g_Config.m_ClDummy].m_Fire % 2 != 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_AmmoCount == 0 &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_HAMMER &&
			GameClient()->m_Snap.m_pLocalCharacter->m_Weapon != WEAPON_NINJA)
		{
			int Weapon;
			for(Weapon = WEAPON_LASER; Weapon > WEAPON_GUN; Weapon--)
			{
				if(Weapon == GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
					continue;
				if(m_aAmmoCount[Weapon] > 0)
					break;
			}
			if(Weapon != GameClient()->m_Snap.m_pLocalCharacter->m_Weapon)
				m_aInputData[g_Config.m_ClDummy].m_WantedWeapon = Weapon + 1;
		}
	}

	// update target pos
	if(GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		// make sure to compensate for smooth dyncam to ensure the cursor stays still in world space if zoomed
		vec2 DyncamOffsetDelta = GameClient()->m_Camera.m_DyncamTargetCameraOffset - GameClient()->m_Camera.m_aDyncamCurrentCameraOffset[g_Config.m_ClDummy];
		float Zoom = GameClient()->m_Camera.m_Zoom;
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_LocalCharacterPos + m_aMousePos[g_Config.m_ClDummy] - DyncamOffsetDelta + DyncamOffsetDelta / Zoom;
	}
	else if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_UsePosition)
	{
		m_aTargetPos[g_Config.m_ClDummy] = GameClient()->m_Snap.m_SpecInfo.m_Position + m_aMousePos[g_Config.m_ClDummy];
	}
	else
	{
		m_aTargetPos[g_Config.m_ClDummy] = m_aMousePos[g_Config.m_ClDummy];
	}
}

bool CControls::OnInput(const IInput::CEvent &Event)
{
    const bool Consume = g_Config.m_ClMioMiddleClick && Event.m_Key == KEY_MOUSE_3 &&
        Client()->State() == IClient::STATE_ONLINE && GameClient()->m_Snap.m_pLocalCharacter &&
        (!GameClient()->m_Chat.IsActive() || g_Config.m_ClMioMultiTask) && !GameClient()->m_Menus.IsActive() &&
        !GameClient()->m_GameConsole.IsActive() && !g_Config.m_ClZzClickGui;
    if(Consume && (Event.m_Flags & IInput::FLAG_PRESS)) m_aMiddleCombo[g_Config.m_ClDummy].m_Pressed = true;
    return Consume;
}

bool CControls::OnCursorMove(float x, float y, IInput::ECursorType CursorType)
{
	if(GameClient()->m_Snap.m_pGameInfoObj && (GameClient()->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_PAUSED))
		return false;

	if(CursorType == IInput::CURSOR_JOYSTICK && g_Config.m_InpControllerAbsolute && GameClient()->m_Snap.m_pGameInfoObj && !GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		vec2 AbsoluteDirection;
		if(Input()->GetActiveJoystick()->Absolute(&AbsoluteDirection.x, &AbsoluteDirection.y))
		{
			m_aMousePos[g_Config.m_ClDummy] = AbsoluteDirection * GetMaxMouseDistance();
			GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::ABSOLUTE;
		}
		return true;
	}

	float Factor = 1.0f;
	if(g_Config.m_ClDyncam && g_Config.m_ClDyncamMousesens)
	{
		Factor = g_Config.m_ClDyncamMousesens / 100.0f;
	}
	else
	{
		switch(CursorType)
		{
		case IInput::CURSOR_MOUSE:
			Factor = g_Config.m_InpMousesens / 100.0f;
			break;
		case IInput::CURSOR_JOYSTICK:
			Factor = g_Config.m_InpControllerSens / 100.0f;
			break;
		default:
			dbg_assert_failed("CControls::OnCursorMove CursorType %d", (int)CursorType);
		}
	}

	if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
		Factor *= GameClient()->m_Camera.m_Zoom;

	m_aMousePos[g_Config.m_ClDummy] += vec2(x, y) * Factor;
	GameClient()->m_Controls.m_aMouseInputType[g_Config.m_ClDummy] = CControls::EMouseInputType::RELATIVE;
	ClampMousePos();
	return true;
}

void CControls::ClampMousePos()
{
	if(GameClient()->m_Snap.m_SpecInfo.m_Active && GameClient()->m_Snap.m_SpecInfo.m_SpectatorId < 0)
	{
		m_aMousePos[g_Config.m_ClDummy].x = std::clamp(m_aMousePos[g_Config.m_ClDummy].x, -201.0f * 32, (Collision()->GetWidth() + 201.0f) * 32.0f);
		m_aMousePos[g_Config.m_ClDummy].y = std::clamp(m_aMousePos[g_Config.m_ClDummy].y, -201.0f * 32, (Collision()->GetHeight() + 201.0f) * 32.0f);
	}
	else
	{
		const float MouseMin = GetMinMouseDistance();
		const bool ChatActive = GameClient()->m_Chat.IsActive();
		const float MouseMax = GetMaxMouseDistance() * (ChatActive ? 2.5f : 1.0f);

		float MouseDistance = length(m_aMousePos[g_Config.m_ClDummy]);
		if(MouseDistance < 0.001f)
		{
			m_aMousePos[g_Config.m_ClDummy].x = 0.001f;
			m_aMousePos[g_Config.m_ClDummy].y = 0;
			MouseDistance = 0.001f;
		}
		if(MouseDistance < MouseMin)
			m_aMousePos[g_Config.m_ClDummy] = normalize_pre_length(m_aMousePos[g_Config.m_ClDummy], MouseDistance) * MouseMin;
		MouseDistance = length(m_aMousePos[g_Config.m_ClDummy]);
		if(MouseDistance > MouseMax)
			m_aMousePos[g_Config.m_ClDummy] = normalize_pre_length(m_aMousePos[g_Config.m_ClDummy], MouseDistance) * MouseMax;

		if(g_Config.m_TcLimitMouseToScreen)
		{
			float Width, Height;
			Graphics()->CalcScreenParams(Graphics()->WorldAspect(), 1.0f, &Width, &Height);
			Height /= 2.0f;
			Width /= 2.0f;
			if(ChatActive)
			{
				Height *= 2.5f;
				Width *= 2.5f;
			}
			if(g_Config.m_TcLimitMouseToScreen == 2)
				Width = Height;
			m_aMousePos[g_Config.m_ClDummy].y = std::clamp(m_aMousePos[g_Config.m_ClDummy].y, -Height, Height);
			m_aMousePos[g_Config.m_ClDummy].x = std::clamp(m_aMousePos[g_Config.m_ClDummy].x, -Width, Width);
		}
	}
}

float CControls::GetMinMouseDistance() const
{
	return g_Config.m_ClDyncam ? g_Config.m_ClDyncamMinDistance : g_Config.m_ClMouseMinDistance;
}

float CControls::GetMaxMouseDistance() const
{
	float CameraMaxDistance = 200.0f;
	float FollowFactor = (g_Config.m_ClDyncam ? g_Config.m_ClDyncamFollowFactor : g_Config.m_ClMouseFollowfactor) / 100.0f;
	float DeadZone = g_Config.m_ClDyncam ? g_Config.m_ClDyncamDeadzone : g_Config.m_ClMouseDeadzone;
	float MaxDistance = g_Config.m_ClDyncam ? g_Config.m_ClDyncamMaxDistance : g_Config.m_ClMouseMaxDistance;
	return minimum((FollowFactor != 0 ? CameraMaxDistance / FollowFactor + DeadZone : MaxDistance), MaxDistance);
}

bool CControls::CheckNewInput()
{
	bool NewInput[2] = {};
	for(int Dummy = 0; Dummy < NUM_DUMMIES; Dummy++)
	{
		CNetObj_PlayerInput TestInput = m_aInputData[Dummy];
		if(Dummy == g_Config.m_ClDummy)
		{
			TestInput.m_Direction = 0;
			if(m_aInputDirectionLeft[Dummy] && !m_aInputDirectionRight[Dummy])
				TestInput.m_Direction = -1;
			if(!m_aInputDirectionLeft[Dummy] && m_aInputDirectionRight[Dummy])
				TestInput.m_Direction = 1;
		}

		if(m_aFastInput[Dummy].m_Direction != TestInput.m_Direction)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Hook != TestInput.m_Hook)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Fire != TestInput.m_Fire)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_Jump != TestInput.m_Jump)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_NextWeapon != TestInput.m_NextWeapon)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_PrevWeapon != TestInput.m_PrevWeapon)
			NewInput[Dummy] = true;
		if(m_aFastInput[Dummy].m_WantedWeapon != TestInput.m_WantedWeapon)
			NewInput[Dummy] = true;

		bool SetMousePos = false;
		// We need to be careful about how we manage the mouse position to avoid mispredicted hooks and fires
		// on the first tick that they activate before we know what mouse position we actually sent to the server
		if(Dummy == g_Config.m_ClDummy)
		{
			if(m_aFastInput[Dummy].m_Hook == 0 && TestInput.m_Hook == 1)
			{
				m_FastInputHookAction = true;
				SetMousePos = true;
			}
			if(m_aFastInput[Dummy].m_Fire != TestInput.m_Fire && TestInput.m_Fire % 2 == 1)
			{
				m_FastInputFireAction = true;
				SetMousePos = true;
			}
			if(!m_FastInputHookAction && !m_FastInputFireAction)
			{
				SetMousePos = true;
			}
		}

		if(SetMousePos)
		{
			TestInput.m_TargetX = (int)m_aMousePos[Dummy].x;
			TestInput.m_TargetY = (int)m_aMousePos[Dummy].y;
		}
		else
		{
			TestInput.m_TargetX = m_aFastInput[Dummy].m_TargetX;
			TestInput.m_TargetY = m_aFastInput[Dummy].m_TargetY;
		}

		m_aFastInput[Dummy] = TestInput;
	}

	if(NewInput[0] || NewInput[1])
		return true;
	else
		return false;
}

// ---------------------------------------------------------------------------------------------
// Bots. They are compiled as part of this translation unit, so CMakeLists.txt does not have to
// be changed. Do NOT add these files to CMakeLists.txt as well (they would be compiled twice).
// ---------------------------------------------------------------------------------------------
#include "autounfreeze.cpp"
#include "mio_bots.cpp"

