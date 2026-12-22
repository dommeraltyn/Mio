/* (c) Magnus Auvinen. See licence.txt in the root of the distribution for more information. */
/* If you are missing that file, acquire a complete release at teeworlds.com.                */
#ifndef GAME_CLIENT_COMPONENTS_CONTROLS_H
#define GAME_CLIENT_COMPONENTS_CONTROLS_H

#include <base/vmath.h>

#include <engine/client.h>
#include <engine/console.h>

#include <generated/protocol.h>

#include <game/client/component.h>

#include "mio_bots.h"
#include "mio_input_helpers.h"
#include "mio_input_actions.h"

class IConfigManager;

class CControls : public CComponent
{
public:
	float GetMinMouseDistance() const;
	float GetMaxMouseDistance() const;

	enum class EMouseInputType
	{
		ABSOLUTE,
		RELATIVE,
		AUTOMATED,
	};

	vec2 m_aMousePos[NUM_DUMMIES];
	vec2 m_aMousePosOnAction[NUM_DUMMIES];
	vec2 m_aTargetPos[NUM_DUMMIES];

	EMouseInputType m_aMouseInputType[NUM_DUMMIES];

	int m_aAmmoCount[NUM_WEAPONS];

	bool m_FakeAimRenderActive;
	vec2 m_FakeAimRenderOffset;

	struct SMiddleCombo
    {
        bool m_Down = false, m_Pressed = false;
        int m_Stage = -1, m_Start = -1, m_LastTick = -1, m_Fire = 0, m_LastShot = -1;
        int m_ShotAttack = -1;
        CNetObj_PlayerInput m_Output{};
    };
    SMiddleCombo m_aMiddleCombo[NUM_DUMMIES]{};
    bool m_aMultiTaskActive[NUM_DUMMIES]{};
    int64_t m_LastSendTime;
	CNetObj_PlayerInput m_aInputData[NUM_DUMMIES];
	CNetObj_PlayerInput m_aLastData[NUM_DUMMIES];
	int m_aInputDirectionLeft[NUM_DUMMIES];
	int m_aInputDirectionRight[NUM_DUMMIES];
	int m_aShowHookColl[NUM_DUMMIES];
	int m_aSaveInBlock[NUM_DUMMIES];
	int m_aAutoDragHeld[NUM_DUMMIES]{};
	int m_aAutoDragTarget[NUM_DUMMIES] = {-1, -1};
	int m_aAutoDragBotHook[NUM_DUMMIES]{}; // 1 while the auto drag hook is bot-driven (never fights the user's own hook)
	int m_aHoldJumpUntil[NUM_DUMMIES]{};
	int m_aHoldJumpDirection[NUM_DUMMIES]{};
    struct SMioMovement
    {
        int m_Id = -1, m_Tick = -1, m_BrakeUntil = -1;
        vec2 m_LastVelocity = vec2(0, 0);
        bool m_JumpReleased = false;
        int m_SprintUntil = -1, m_NextSprint = -1;
        vec2 m_SprintAim = vec2(0, 0);
        int m_TraversalUntil=-1, m_NextTraversal=-1;
        int m_LastManualDirection = 0;
        int m_StopDirection = 0;
        int m_EmittedStop = 0;
        int m_TraversalKind=0, m_TraversalDirection=0;
        float m_TraversalLandingY=0;
        vec2 m_TraversalAim=vec2(0,0);
    };
    SMioMovement m_aMioMovement[NUM_DUMMIES];
    MioInputActions::CMultiCombat m_aMultiCombat[NUM_DUMMIES];
	int m_aAssistTick[NUM_DUMMIES] = {-1, -1};
	vec2 m_aAssistVelocity[NUM_DUMMIES]{};
	SMioBlockState m_aSpawnBlock[NUM_DUMMIES]{};
	SMioBlockState m_aManagedSpawnBlock[63]{};
	struct SRehookState : SMioRehookRetry
	{
		int m_Target = -1, m_Expires = 0;
		int m_ClientId = -1, m_Tick = -1;
		int m_Hook = 0, m_AimX = 0, m_AimY = -1;
        bool m_UserFire = false;
		bool m_UserHook = false, m_Active = false, m_ManualReset = false;
	};
	SRehookState m_aRehook[NUM_DUMMIES]{};

	bool m_ZzFngDecisionValid = false;
	bool m_ZzFngDecisionTrigger = false;
	int m_ZzFngDecisionBounces = 0;
	vec2 m_ZzFngDecisionStart = vec2(0.0f, 0.0f);
	vec2 m_ZzFngDecisionDir = vec2(1.0f, 0.0f);
	float m_ZzFngDecisionTravel = 0.0f;
	int m_ZzFngDecisionTick = -1;

	// TClient
	CNetObj_PlayerInput m_aFastInput[NUM_DUMMIES];
	bool m_FastInputHookAction = false;
	bool m_FastInputFireAction = false;

	CControls();
	int Sizeof() const override { return sizeof(*this); }

	void OnInterfacesInit(CGameClient *pClient) override;
	void OnReset() override;
	void OnMapLoad() override;
	void OnRender() override;
	void OnMessage(int MsgType, void *pRawMsg) override;
	bool OnCursorMove(float x, float y, IInput::ECursorType CursorType) override;
    bool OnInput(const IInput::CEvent &Event) override;
	void OnConsoleInit() override;
	virtual void OnPlayerDeath();

	int SnapInput(int *pData);
	void ApplyBots(CNetObj_PlayerInput *pInput);
	void ApplyMioAssists(CNetObj_PlayerInput *pInput);
	// Spawn Block (Combat): drives the tee of `Connection` while enabled. Returns false when
	// the caller must keep its own input (feature off, dead tee, user take-over, ...).
	bool SpawnBlockEnabled() const;
	bool SpawnBlockBothEnabled() const;
	bool SpawnBlockInput(int Connection, CNetObj_PlayerInput *pInput, const CNetObj_PlayerInput *pUserInput, int ManagedSlot = 0, int ManagedId = -1);
	void ResetSpawnBlock(int Connection);
	void ResetSpawnBlockAll();
	// settings/persistence for the Mio bots (stored outside CConfig, see mio_bots.h)
	void MioBotsOnConsoleInit();
	static void ConMioBotsSet(IConsole::IResult *pResult, void *pUserData);
	static void MioBotsConfigSave(IConfigManager *pConfigManager, void *pUserData);
	void ClampMousePos();
	void ResetInput(int Dummy);
	bool CheckNewInput();
	bool m_LaserUnfreezeAimActive = false;
	vec2 m_LaserUnfreezeAimOffset = vec2(0, 0);

private:
	static void ConKeyInputState(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputCounter(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputSet(IConsole::IResult *pResult, void *pUserData);
	static void ConKeyInputNextPrevWeapon(IConsole::IResult *pResult, void *pUserData);
};
#endif
