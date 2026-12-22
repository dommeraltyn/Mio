/* (c) DDNet TAS mod. See licence.txt in the root of the distribution for more information. */
#ifndef GAME_CLIENT_COMPONENTS_TAS_H
#define GAME_CLIENT_COMPONENTS_TAS_H

// TAS (tool-assisted speedrun) for your tee AND your dummy.
//
// How it works:
//  * the TAS runs in its own copy of the client prediction world (the same physics code the client
//    uses to predict you), so it can be paused, stepped tick by tick, slowed down and rewound
//  * v3: up to two tees are recorded at the same time - the tee you play and your dummy. Each one
//    has its own track of inputs. You always record the tee you control right now: switch with
//    cl_dummy (default key X) at any tick. The other tee replays its track (or stands still after
//    its end), so a dummy run is made in passes: record the main tee, go back, switch to the dummy,
//    record it while the main tee replays (with cl_dummy_copy_moves both tracks get your keys).
//  * while the TAS is active your real tees on the server get an empty input and stand still,
//    the camera and the rendered tees show the TAS tees
//  * the finished run can be played back on the server (tas_play): the tees are killed (or not, see
//    cl_tas_from_spawn), the client waits until they stand still on their start spots and then sends
//    the recorded input of both tees tick by tick (optionally recording a demo). Small desyncs are
//    corrected (cl_tas_correct), the last pixels to the start spot are walked automatically
//    (cl_tas_auto_return). Undo / redo (tas_undo / tas_redo) for every overwrite.
//  * tas_bind_defaults binds the TAS keys (only keys that are still free)
//
// Like the other client bots this component is not in the component list of CGameClient,
// CControls drives it (OnInterfacesInit / OnReset / OnMapLoad / OnConsoleInit / OverrideInput),
// CGameClient::OnSnapInput calls OverrideDummyInput and CFreezeBars::OnRender calls OnRender.

#include <base/vmath.h>

#include <engine/console.h>

#include <game/client/component.h>
#include <game/client/prediction/gameworld.h>
#include <game/gamecore.h>
#include <generated/protocol.h>

#include <memory>
#include <optional>
#include <vector>

class CCharacter;

class CTas : public CComponent
{
	friend class CFentBot; // writes the found run into the recording

public:
	enum
	{
		MAX_SAVESTATES = 10,
		KEYFRAME_INTERVAL = 25, // a copy of the world every 25 ticks (0.5 s) for fast rewinding
		MAX_TEES = MAX_CLIENTS, // local tracks, including owned manager tees
	};

	enum EState
	{
		STATE_OFF = 0,
		STATE_WAIT_SPAWN, // tas_start with "start from spawn": waiting until the tees stand on the spawn
		STATE_ACTIVE, // the TAS world runs / is paused
		STATE_PLAY_WAIT, // tas_play: waiting until the real tees stand still on their start spots
		STATE_PLAYING, // tas_play: the recorded input is sent to the server
	};

	CTas();
	~CTas() override;
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override;
	void OnMapLoad() override;
	void OnConsoleInit() override;
	void OnRender() override; // called from CFreezeBars::OnRender (world + HUD drawing, time stepping)

	// called from CControls::SnapInput with the input that would be sent to the server for the tee you
	// control. Returns true when the TAS changed it (then it has to be sent every tick)
	bool OverrideInput(CNetObj_PlayerInput *pInput);
	// called from CGameClient::OnSnapInput for the other connection (your dummy).
	// Returns true when the TAS controls it, *pInput is then the input to send
	bool OverrideDummyInput(CNetObj_PlayerInput *pInput);
	// called at the end of CGameClient::UpdateRenderedCharacters: show the TAS tees instead of the real ones
	void OverrideRender();

	// state for the menu
	EState State() const { return m_State; }
	bool IsActive() const { return m_State == STATE_ACTIVE; }
	bool IsRunning() const { return m_State != STATE_OFF; }
	bool ControlsConnection(int Conn) const { return m_State != STATE_OFF && (m_State == STATE_WAIT_SPAWN || SlotOfConn(Conn) >= 0); }
	bool IsPaused() const { return m_Paused; }
	bool IsRecordMode() const { return m_RecordMode; }
	int CurrentTick() const { return m_Tick; }
	int NumTicks() const { return RunLength(); }
	int NumTees() const { return m_NumTracks; }
	int TrackTicks(int Slot) const { return Slot >= 0 && Slot < m_NumTracks ? (int)m_aTracks[Slot].m_vInputs.size() : 0; }
	int ActiveSlot() const; // the track you record now (-1: the tee you control is not part of the TAS)
	bool SlotIsDummy(int Slot) const { return Slot >= 0 && Slot < m_NumTracks && m_aTracks[Slot].m_Conn == 1; }
	bool HasSavestate(int Slot) const { return Slot >= 0 && Slot < MAX_SAVESTATES && m_aSavestates[Slot].m_Used; }
	int SavestateTick(int Slot) const { return HasSavestate(Slot) ? m_aSavestates[Slot].m_Tick : -1; }
	const char *StatusText() const { return m_aStatus; }
	bool CanPlayOnServer() const;
	int PlaybackDesync() const;
	int NumCorrected() const;

	// actions (console commands and menu buttons)
	void PopulateMapPickups(CGameWorld &World) { InjectMapPickups(World, vec2(0, 0)); }
	void Start();
	void StartEx(bool FromSpawn);
	void Stop();
	void Toggle();
	void SetPaused(bool Paused);
	void TogglePause() { SetPaused(!m_Paused); }
	void Step(int Ticks);
	void Back(int Ticks);
	void Goto(int Tick);
	void Restart() { Goto(0); }
	void SetRecordMode(bool Record);
	void ToggleMode() { SetRecordMode(!m_RecordMode); }
	void ClearFromHere(bool AllTees = false); // remove the recorded input after the current tick
	void SaveState(int Slot);
	void LoadState(int Slot);
	bool SaveFile(const char *pName);
	bool LoadFile(const char *pName);
	void PlayOnServer();
	void StopPlayback(const char *pReason);
	void Undo();
	void Redo();
	bool CanUndo() const { return !m_vUndo.empty(); }
	bool CanRedo() const { return !m_vRedo.empty(); }
	void SpeedUp();
	void SpeedDown();
	int BindDefaults(); // binds the TAS keys that are still free, returns how many

private:
	struct STrack
	{
		int m_Conn = 0; // connection: 0 = main tee, 1 = dummy
		int m_Id = -1; // client id of the tee in the TAS world
		// recording, counters (fire, next / prev weapon) are stored relative to 0
		std::vector<CNetObj_PlayerInput> m_vInputs;
		std::vector<bool> m_vFreezeContacts; // reconstructed with the path; intentional freeze in manual TAS is allowed
		std::vector<vec2> m_vPath; // m_vPath[i] = position after input i
		vec2 m_StartPos = vec2(0.0f, 0.0f);
		vec2 m_StartVel = vec2(0.0f, 0.0f);
		int m_aWorldBase[3] = {0, 0, 0}; // counter base of the TAS world: fire, next weapon, prev weapon
		int m_aPlayBase[3] = {0, 0, 0}; // counter base of the playback on the server
		int m_LastUserNext = 0;
		int m_LastUserPrev = 0;
		// rendering
		CCharacterCore m_PrevCore;
		CCharacterCore m_CurCore;
		bool m_HasCore = false;
		int m_CurWeapon = 0;
		bool m_WasFrozen = false;
		// playback
		float m_MaxDesync = 0.0f;
		float m_CurDesync = 0.0f;
		float m_CurOffset = 0.0f;
		int m_CachedPlayIndex = -1;
		CNetObj_PlayerInput m_CachedPlayInput{};
		int m_NumCorrected = 0;
		bool m_Returning = false;
		bool m_EmergencyStop = false;
		int m_StopStableTicks = 0;
		int m_RestSinceTick = -1;
		vec2 m_RestPos = vec2(0.0f, 0.0f);
		bool m_AtRest = false;
		float m_StartDist = -1.0f;
	};

	struct SFileStart
	{
		vec2 m_Pos;
		vec2 m_Vel;
	};

	struct SInputs
	{
		std::vector<CNetObj_PlayerInput> m_avInputs[MAX_TEES];
		std::optional<SFileStart> m_aStarts[MAX_TEES];
	};

	struct SSavestate
	{
		bool m_Used = false;
		int m_Tick = 0;
		SInputs m_Inputs;
	};

	EState m_State = STATE_OFF;
	bool m_Paused = true;
	bool m_ShowRealTee = false; // after server playback, until explicit TAS editing/navigation
	bool m_RecordMode = true;
	bool m_FromSpawn = false; // the TAS was started on the spawn (needed for tas_play)

	STrack m_aTracks[MAX_TEES];
	int m_NumTracks = 0;
	int m_Tick = 0;
	int m_RecordSlot = -1; // explicit local track selection, -1 follows cl_dummy
	int m_LastDummy = -1; // cl_dummy of the last frame (switching the recorded tee)

	// worlds
	CGameWorld m_World; // current TAS world (state after m_Tick inputs)
	CGameWorld m_PreviewWorld;
	std::vector<std::unique_ptr<CGameWorld>> m_vpKeyframes; // m_vpKeyframes[k] = state after k * KEYFRAME_INTERVAL inputs

	// rendering
	double m_TimeAcc = 0.0;
	float m_Intra = 1.0f;
	int64_t m_LastTime = 0;
	std::vector<vec2> m_avPreview[MAX_TEES];
	bool m_Seeking = false; // Goto: no auto pause while re-simulating

	// preview cache: the preview is only recomputed when something changed (not every frame)
	int m_WorldVersion = 0; // incremented on every change of m_World / the inputs / mode
	int m_PreviewVersion = -1;
	int m_PreviewTick = -1;
	int m_PreviewLen = -1;
	int m_PreviewSlot = -2;
	bool m_PreviewRecord = true;
	int64_t m_PreviewTime = 0;
	CNetObj_PlayerInput m_PreviewHeld = {};

	// key taps between two TAS ticks (slow speed): a short tap of jump / hook / fire is not lost
	bool m_LatchJump = false;
	bool m_LatchHook = false;
	bool m_LatchFire = false;
	int m_LatchLastFire = 0;
	// holding keys (+tas_forward / +tas_rewind)
	bool m_HoldForward = false;
	bool m_HoldRewind = false;

	// savestates
	SSavestate m_aSavestates[MAX_SAVESTATES];

	// pending load (a file loaded before the TAS world exists)
	bool m_HasPendingInputs = false;
	SInputs m_PendingInputs;
	int m_PendingNumTracks = 0;

	// waiting for the spawn / the start spots
	float m_WaitStart = 0.0f;

	// server playback
	int m_PlayStartTick = -1;
	bool m_PlayDemo = false;
	int m_KillRetries = 0;
	bool m_UserMoved = false; // you walked during the wait for the playback (no more kill retries)

	char m_aStatus[256];

	// playback helpers: auto return to the start spot + desync correction (real = predicted world)
	CGameWorld m_RealBase;
	CGameWorld m_RealSim;
	bool PrepareRealBase(int Id);
	void StepReal(CGameWorld &World, const int *pIds, const CNetObj_PlayerInput *pInputs, int Num);
	bool ReturnInput(int Slot, CNetObj_PlayerInput *pInput);
	void CorrectInput(int Slot, int Index, CNetObj_PlayerInput *pInput);
	bool SafeStopInput(int Slot, CNetObj_PlayerInput *pInput);
	vec2 RecPosBefore(const STrack &Track, int Index) const;
	int RealId(int Slot) const;
	CNetObj_PlayerInput SentInput(int Conn) const; // the last input sent on a connection
	CNetObj_PlayerInput NeutralFrom(const CNetObj_PlayerInput &Base) const;
	CNetObj_PlayerInput PlaybackInput(int Slot, CNetObj_PlayerInput Base);
	void KillTees();
	void SyncUserCounters();

	// undo / redo of the recorded input
	std::vector<SInputs> m_vUndo;
	std::vector<SInputs> m_vRedo;
	SInputs CurrentInputs() const;
	void PushUndo();
	void RestoreInputs(SInputs &&Inputs);

	// helpers
	void Clear();
	void SetStatus(const char *pText);
	bool BeginWorld(int WantTracks); // copy the predicted world into the TAS world
	void InjectMapPickups(CGameWorld &World, vec2 Center);
	int SlotOfConn(int Conn) const;
	int ViewSlot() const; // the track shown / checked (active slot or the first one)
	CCharacter *TasChar(); // the TAS tee you control (FentBot)
	CCharacter *SlotChar(int Slot) { return Slot >= 0 && Slot < m_NumTracks ? m_World.GetCharacterById(m_aTracks[Slot].m_Id) : nullptr; }
	int RunLength() const;
	static CNetObj_PlayerInput TrackInput(const STrack &Track, int Tick); // after the end: let go of everything
	CNetObj_PlayerInput SampleUserInput(const CNetObj_PlayerInput &Prev, bool Consume);
	static CNetObj_PlayerInput ToWorld(const CNetObj_PlayerInput &Norm, const int *pBase);
	// one tick of all TAS tees (same order as CGameClient::OnPredict). OverrideSlot / pOverride: use
	// this input for one tee instead of its track
	void StepWorld(CGameWorld &World, int Tick, int OverrideSlot = -1, const CNetObj_PlayerInput *pOverride = nullptr);
	bool Advance(bool Record); // one tick, false if not possible (end of replay / dead)
	void WriteInput(int Slot, int Tick, const CNetObj_PlayerInput &In); // overwrite from Tick on
	void ReplaceFrom(int Slot, int Tick, const std::vector<CNetObj_PlayerInput> &vInputs); // FentBot
	void InvalidateFrom(int Tick);
	void PushKeyframeIfNeeded();
	void UpdateCores(bool Reset);
	void Activate(bool FromSpawn); // STATE_WAIT_SPAWN / start -> STATE_ACTIVE
	void PollUserInput();
	void ClearLatches();
	void Touch() { m_WorldVersion++; }
	void UpdateTime();
	void UpdateWait();
	void UpdatePlayback();
	void UpdatePreview();
	void UpdateDummySwitch();
	bool IsAtRest(int Slot, int *pTick, vec2 *pPos);
	void ApplyPendingInputs();
	void RenderWorldDebug();
	void RenderHud();
	bool AnyUiActive() const;
	bool WantDummy() const;

	static void ConToggle(IConsole::IResult *pResult, void *pUserData);
	static void ConStart(IConsole::IResult *pResult, void *pUserData);
	static void ConStop(IConsole::IResult *pResult, void *pUserData);
	static void ConPause(IConsole::IResult *pResult, void *pUserData);
	static void ConStep(IConsole::IResult *pResult, void *pUserData);
	static void ConBack(IConsole::IResult *pResult, void *pUserData);
	static void ConGoto(IConsole::IResult *pResult, void *pUserData);
	static void ConRestart(IConsole::IResult *pResult, void *pUserData);
	static void ConMode(IConsole::IResult *pResult, void *pUserData);
	static void ConClear(IConsole::IResult *pResult, void *pUserData);
	static void ConSpeed(IConsole::IResult *pResult, void *pUserData);
	static void ConSpeedUp(IConsole::IResult *pResult, void *pUserData);
	static void ConSpeedDown(IConsole::IResult *pResult, void *pUserData);
	static void ConForward(IConsole::IResult *pResult, void *pUserData);
	static void ConRewind(IConsole::IResult *pResult, void *pUserData);
	static void ConSaveState(IConsole::IResult *pResult, void *pUserData);
	static void ConLoadState(IConsole::IResult *pResult, void *pUserData);
	static void ConSave(IConsole::IResult *pResult, void *pUserData);
	static void ConLoad(IConsole::IResult *pResult, void *pUserData);
	static void ConPlay(IConsole::IResult *pResult, void *pUserData);
	static void ConPlayStop(IConsole::IResult *pResult, void *pUserData);
	static void ConUndo(IConsole::IResult *pResult, void *pUserData);
	static void ConRedo(IConsole::IResult *pResult, void *pUserData);
	static void ConBindDefaults(IConsole::IResult *pResult, void *pUserData);
};

#endif
