#ifndef GAME_CLIENT_COMPONENTS_AUTOUNFREEZE_H
#define GAME_CLIENT_COMPONENTS_AUTOUNFREEZE_H

// AutoUnfreezeBot: "laser autounfreeze".
//
// How it works (DDRace rules, the same code runs in the client prediction):
//  * a laser that hits a frozen tee unfreezes it, after at least one bounce it can hit its own shooter
//  * a frozen tee can't shoot, so the shot has to be fired BEFORE the tee touches the freeze:
//    the bot aims a bouncing laser so that it comes back and hits the tee right after it got frozen
//  * after the unfreeze the bot takes over (optional), jumps / hooks out of the freeze, and as soon as
//    the laser is reloaded it shoots again if the tee is going to be frozen again
// Everything is checked with the prediction world, the bot only shoots when the simulation says the
// shot really unfreezes you.

#include <base/vmath.h>

#include <game/client/component.h>
#include <game/client/prediction/gameworld.h>
#include <generated/protocol.h>

#include <cstdint>
#include <utility>
#include <vector>

class CCharacter;

class CAutoUnfreeze : public CComponent
{
public:
	CAutoUnfreeze();
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override;
	void OnMapLoad() override;
	void OnRender() override;

	// called from CControls::SnapInput for the tee you control (after AutopilotBot)
	void OverrideInput(CNetObj_PlayerInput *pInput);

	bool IsEnabled() const;
	bool IsInControl() const { return m_Mode == MODE_RESCUE; }
	const char *StatusText() const { return m_aStatus; }
	int NumShots() const { return m_NumShots; }
	int NumRescues() const { return m_NumRescues; }

private:
	enum
	{
		MODE_IDLE = 0,
		MODE_ARMED, // a freeze is coming: a shot is planned or the laser is on its way
		MODE_RESCUE, // unfrozen by the laser: the bot moves the tee out of the freeze
	};
	enum
	{
		CELL_AIR = 0,
		CELL_SOLID,
		CELL_FREEZE,
		CELL_DEATH,
	};

	struct SPlan
	{
		int m_FireTick = -1; // relative tick of the laser shot, -1 = no shot
		float m_FireAngle = 0.0f;
		bool m_Move = false; // the bot moves the tee once it got frozen / unfrozen
		int m_Split = 6; // ticks of phase 0 after the unfreeze
		int m_aDir[2] = {0, 0};
		bool m_aJump[2] = {false, false};
		bool m_aHook[2] = {false, false};
		float m_aAim[2] = {-1.5707963f, -1.5707963f};
	};

	struct SResult
	{
		float m_Score = -1e9f;
		int m_FirstFreeze = -1;
		int m_Unfreeze = -1;
		int m_FrozenTicks = 0;
		bool m_EndFrozen = false;
		bool m_Dead = false;
	};

	struct SShot
	{
		int m_Tick;
		float m_Angle;
		int m_HitTick;
		float m_Rating;
	};

	// map
	int m_Width = 0;
	int m_Height = 0;
	std::vector<uint8_t> m_vCells;
	std::vector<float> m_vFreezeDist;
	bool m_MapReady = false;
	void AnalyzeMap();
	int CellAt(vec2 Pos) const;
	float FreezeDistAt(vec2 Pos) const;

	// worlds
	CGameWorld m_BaseWorld;
	CGameWorld m_SimWorld;
	int m_LocalId = -1;
	CNetObj_PlayerInput m_UserInput = {};
	int m_FireBase = 0;
	bool m_StartFrozen = false;

	// state
	int m_Mode = MODE_IDLE;
	SPlan m_Plan;
	bool m_HasPlan = false;
	bool m_LaserInFlight = false;
	int m_FireOffset = 0;
	int m_RescueTicks = 0;
	int m_ArmedTicks = 0;
	int m_SavedWeapon = -1;
	int m_RestoreWeaponTicks = 0;
	int m_WeaponSwitchWaitTicks = 0;
	bool m_WasFrozen = false;
	int m_NumShots = 0;
	int m_NumRescues = 0;
	int m_TeammateCooldown = 0;
	int m_SearchCooldown = 0; // the shot search found nothing: don't repeat it every tick (that lagged)
	int m_LastNoShotFreeze = -1;

	// debug
	std::vector<vec2> m_vDebugPath;
	std::vector<std::pair<vec2, vec2>> m_vDebugLaser;
	char m_aStatus[192];

	bool IsFrozen(CCharacter *pChar) const;
	int FireDelayTicks(int Weapon) const;
	int BounceDelayTicks() const;
	void BuildInput(const SPlan &Plan, int t, bool Control, int Rel, CNetObj_PlayerInput *pIn) const;
	void Simulate(const SPlan &Plan, bool StartInControl, int Horizon, SResult *pRes, std::vector<vec2> *pvPath, std::vector<uint8_t> *pvFrozen);
	void TraceLaser(vec2 From, vec2 Dir, std::vector<std::pair<vec2, vec2>> &vSegments) const;
	void FindShots(const std::vector<vec2> &vPath, const std::vector<uint8_t> &vFrozen, vec2 Start, int FirstTick, int LastTick, int MaxShots, std::vector<SShot> &vShots, int64_t Deadline) const;
	void EscapePlans(vec2 Pos, std::vector<SPlan> &vPlans) const;
	bool TeammateShot(CNetObj_PlayerInput *pInput, CCharacter *pMe);
	void SetFire(CNetObj_PlayerInput *pInput, bool Pressed);
	void PassThrough(CNetObj_PlayerInput *pInput);
	void ShiftPlan(SPlan &Plan, bool Frozen) const;
};

#endif
