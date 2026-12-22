/* AutoUnfreezeBot - laser autounfreeze. See autounfreeze.h for the idea. */
#include "autounfreeze.h"
#include "bot_utils.h"

#include <base/math.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>

namespace
{
constexpr float AU_PI = 3.14159265358979f;
constexpr float AU_HIT_RADIUS = 27.0f; // CCharacter proximity radius is 28

float AU_SegmentDistance(vec2 A, vec2 B, vec2 P)
{
	const vec2 AB = B - A;
	const float Len2 = dot(AB, AB);
	if(Len2 <= 0.0001f)
		return distance(A, P);
	const float t = std::clamp(dot(P - A, AB) / Len2, 0.0f, 1.0f);
	return distance(A + AB * t, P);
}

// aim length of the bot input: the server normalizes the target, a long vector means a precise
// angle (with 256 the angle error is up to ~0.2 degrees, enough to miss after a few bounces)
constexpr float AU_AIM_LEN = 1024.0f;

int AU_AimX(float Angle) { return (int)(std::cos(Angle) * AU_AIM_LEN); }
int AU_AimY(float Angle) { return (int)(std::sin(Angle) * AU_AIM_LEN); }

// the direction the server will really use for this angle (same quantization as the input)
vec2 AU_AimDir(float Angle)
{
	const vec2 Dir((float)AU_AimX(Angle), (float)AU_AimY(Angle));
	return length(Dir) > 0.0f ? normalize(Dir) : vec2(0.0f, -1.0f);
}

bool AU_IsFreezeTile(int Index)
{
	return Index == TILE_FREEZE || Index == TILE_DFREEZE || Index == TILE_LFREEZE;
}
} // namespace

CAutoUnfreeze::CAutoUnfreeze()
{
	m_aStatus[0] = '\0';
}

void CAutoUnfreeze::OnReset()
{
	m_LocalId = -1;
	m_Mode = MODE_IDLE;
	m_HasPlan = false;
	m_LaserInFlight = false;
	m_RescueTicks = 0;
	m_ArmedTicks = 0;
	m_RestoreWeaponTicks = 0;
	m_WeaponSwitchWaitTicks = 0;
	m_SavedWeapon = -1;
	m_WasFrozen = false;
	m_TeammateCooldown = 0;
	m_SearchCooldown = 0;
	m_vDebugPath.clear();
	m_vDebugLaser.clear();
}

void CAutoUnfreeze::OnMapLoad()
{
	m_MapReady = false;
	m_vCells.clear();
	m_vFreezeDist.clear();
	OnReset();
}

bool CAutoUnfreeze::IsEnabled() const
{
	return g_Config.m_ClUnfreezeBot && Client()->State() == IClient::STATE_ONLINE && GameClient()->m_Snap.m_pLocalCharacter != nullptr && GameClient()->m_Snap.m_LocalClientId >= 0;
}

// ---------------------------------------------------------------------------------------------
// map
// ---------------------------------------------------------------------------------------------

void CAutoUnfreeze::AnalyzeMap()
{
	CCollision *pCollision = Collision();
	m_Width = pCollision->GetWidth();
	m_Height = pCollision->GetHeight();
	if(m_Width <= 0 || m_Height <= 0)
	{
		m_MapReady = false;
		return;
	}
	const int NumCells = m_Width * m_Height;
	m_vCells.assign(NumCells, CELL_AIR);
	for(int i = 0; i < NumCells; i++)
	{
		const int Game = pCollision->GetTileIndex(i);
		const int Front = pCollision->GetFrontTileIndex(i);
		if(Game == TILE_SOLID || Game == TILE_NOHOOK)
			m_vCells[i] = CELL_SOLID;
		else if(Game == TILE_DEATH || Front == TILE_DEATH)
			m_vCells[i] = CELL_DEATH;
		else if(AU_IsFreezeTile(Game) || AU_IsFreezeTile(Front) || AU_IsFreezeTile(pCollision->GetSwitchType(i)))
			m_vCells[i] = CELL_FREEZE;
	}

	// distance to the nearest freeze / death tile in tiles (capped)
	constexpr float Cap = 10.0f;
	m_vFreezeDist.assign(NumCells, Cap);
	using TItem = std::pair<float, int>;
	std::priority_queue<TItem, std::vector<TItem>, std::greater<>> Queue;
	for(int i = 0; i < NumCells; i++)
		if(m_vCells[i] == CELL_FREEZE || m_vCells[i] == CELL_DEATH)
		{
			m_vFreezeDist[i] = 0.0f;
			Queue.emplace(0.0f, i);
		}
	static const int s_aDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
	static const int s_aDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
	while(!Queue.empty())
	{
		const auto [Dist, Cell] = Queue.top();
		Queue.pop();
		if(Dist > m_vFreezeDist[Cell])
			continue;
		const int x = Cell % m_Width, y = Cell / m_Width;
		for(int k = 0; k < 8; k++)
		{
			const int Nx = x + s_aDx[k], Ny = y + s_aDy[k];
			if(Nx < 0 || Ny < 0 || Nx >= m_Width || Ny >= m_Height)
				continue;
			const int Next = Ny * m_Width + Nx;
			const float NewDist = Dist + (k < 4 ? 1.0f : 1.4142f);
			if(NewDist < m_vFreezeDist[Next])
			{
				m_vFreezeDist[Next] = NewDist;
				Queue.emplace(NewDist, Next);
			}
		}
	}
	m_MapReady = true;
}

int CAutoUnfreeze::CellAt(vec2 Pos) const
{
	const int x = (int)std::floor(Pos.x / 32.0f), y = (int)std::floor(Pos.y / 32.0f);
	if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
		return CELL_SOLID;
	return m_vCells[y * m_Width + x];
}

float CAutoUnfreeze::FreezeDistAt(vec2 Pos) const
{
	if(m_vFreezeDist.empty())
		return 10.0f;
	const float Fx = Pos.x / 32.0f - 0.5f, Fy = Pos.y / 32.0f - 0.5f;
	const int X0 = (int)std::floor(Fx), Y0 = (int)std::floor(Fy);
	const float Tx = Fx - X0, Ty = Fy - Y0;
	float Sum = 0.0f;
	for(int j = 0; j < 2; j++)
		for(int i = 0; i < 2; i++)
		{
			const int x = std::clamp(X0 + i, 0, m_Width - 1), y = std::clamp(Y0 + j, 0, m_Height - 1);
			Sum += m_vFreezeDist[y * m_Width + x] * (i ? Tx : 1.0f - Tx) * (j ? Ty : 1.0f - Ty);
		}
	return Sum;
}

// ---------------------------------------------------------------------------------------------
// helpers
// ---------------------------------------------------------------------------------------------

bool CAutoUnfreeze::IsFrozen(CCharacter *pChar) const
{
	return pChar->m_FreezeTime > 0 || pChar->Core()->m_DeepFrozen || pChar->Core()->m_LiveFrozen;
}

int CAutoUnfreeze::FireDelayTicks(int Weapon) const
{
	if(Weapon < 0 || Weapon >= NUM_WEAPONS)
		return 0;
	return (int)(GameClient()->m_aTuning[g_Config.m_ClDummy].GetWeaponFireDelay(Weapon) * (float)SERVER_TICK_SPEED);
}

int CAutoUnfreeze::BounceDelayTicks() const
{
	// CLaser::Tick: bounce when (GameTick - EvalTick) > TickSpeed * Delay / 1000
	const float Delay = (float)GameClient()->m_aTuning[g_Config.m_ClDummy].m_LaserBounceDelay * (float)SERVER_TICK_SPEED / 1000.0f;
	return std::max(1, (int)std::floor(Delay) + 1);
}

void CAutoUnfreeze::SetFire(CNetObj_PlayerInput *pInput, bool Pressed)
{
	// the fire value is a counter (odd = pressed). We only ever add to our offset, so the counter
	// the server sees never goes backwards.
	int Cur = (m_UserInput.m_Fire + m_FireOffset) & INPUT_STATE_MASK;
	if(((Cur & 1) != 0) != Pressed)
	{
		m_FireOffset = (m_FireOffset + 1) & INPUT_STATE_MASK;
		Cur = (Cur + 1) & INPUT_STATE_MASK;
	}
	pInput->m_Fire = Cur;
}

void CAutoUnfreeze::PassThrough(CNetObj_PlayerInput *pInput)
{
	// give the fire button back to the user: same "pressed" state as his key
	if(m_FireOffset & 1)
		m_FireOffset = (m_FireOffset + 1) & INPUT_STATE_MASK;
	pInput->m_Fire = (m_UserInput.m_Fire + m_FireOffset) & INPUT_STATE_MASK;
	pInput->m_TargetX = m_UserInput.m_TargetX;
	pInput->m_TargetY = m_UserInput.m_TargetY;
	if(m_RestoreWeaponTicks > 0)
	{
		m_RestoreWeaponTicks = 0;
		if(m_SavedWeapon >= 0 && m_SavedWeapon != WEAPON_LASER &&
			m_UserInput.m_WantedWeapon == 0 && m_UserInput.m_NextWeapon == 0 && m_UserInput.m_PrevWeapon == 0)
		{
			pInput->m_WantedWeapon = m_SavedWeapon + 1;
		}
	}
}

void CAutoUnfreeze::ShiftPlan(SPlan &Plan, bool MovementRunning) const
{
	if(Plan.m_FireTick >= 0)
		Plan.m_FireTick--;
	if(MovementRunning && Plan.m_Move)
	{
		if(Plan.m_Split > 0)
		{
			Plan.m_Split--;
			Plan.m_aJump[0] = false;
		}
		else
			Plan.m_aJump[1] = false;
	}
}

// ---------------------------------------------------------------------------------------------
// simulation
// ---------------------------------------------------------------------------------------------

void CAutoUnfreeze::BuildInput(const SPlan &Plan, int t, bool Control, int Rel, CNetObj_PlayerInput *pIn) const
{
	*pIn = m_UserInput;
	if(Control)
	{
		// Rel <= 0: the tee is (still) frozen, hold phase 0 so the jump / hook happen in the very
		// first tick after the laser hit (a frozen tee ignores the input, the held key "fires" then)
		const int Phase = Rel < Plan.m_Split ? 0 : 1;
		pIn->m_Direction = Plan.m_aDir[Phase];
		pIn->m_Jump = Phase == 0 ? (Plan.m_aJump[0] && Rel <= 0) : (Plan.m_aJump[1] && Rel == Plan.m_Split);
		pIn->m_Hook = Plan.m_aHook[Phase];
		pIn->m_TargetX = AU_AimX(Plan.m_aAim[Phase]);
		pIn->m_TargetY = AU_AimY(Plan.m_aAim[Phase]);
	}
	int Fire = m_FireBase;
	if(Plan.m_FireTick >= 0)
	{
		pIn->m_WantedWeapon = WEAPON_LASER + 1;
		if(t == Plan.m_FireTick)
		{
			Fire += 1;
			pIn->m_TargetX = AU_AimX(Plan.m_FireAngle);
			pIn->m_TargetY = AU_AimY(Plan.m_FireAngle);
		}
		else if(t > Plan.m_FireTick)
			Fire += 2;
	}
	pIn->m_Fire = Fire & INPUT_STATE_MASK;
	if(pIn->m_TargetX == 0 && pIn->m_TargetY == 0)
		pIn->m_TargetY = -1;
}

void CAutoUnfreeze::Simulate(const SPlan &Plan, bool StartInControl, int Horizon, SResult *pRes, std::vector<vec2> *pvPath, std::vector<uint8_t> *pvFrozen)
{
	*pRes = SResult();
	if(pvPath)
		pvPath->clear();
	if(pvFrozen)
		pvFrozen->clear();

	BotDetachedCopy(m_SimWorld, m_BaseWorld, false);
	CCharacter *pChar = m_SimWorld.GetCharacterById(m_LocalId);
	if(!pChar)
	{
		pRes->m_Dead = true;
		pRes->m_Score = -1e7f;
		return;
	}

	bool Control = StartInControl;
	bool SeenFrozen = m_StartFrozen;
	int RelBase = (StartInControl && !m_StartFrozen) ? 0 : -1;
	CNetObj_PlayerInput Input;
	vec2 Pos = pChar->Core()->m_Pos;
	for(int t = 0; t < Horizon; t++)
	{
		const int Rel = RelBase >= 0 ? t - RelBase : 0;
		BuildInput(Plan, t, Control, Rel, &Input);
		pChar->OnDirectInput(&Input);
		m_SimWorld.m_GameTick++;
		pChar->OnPredictedInput(&Input);
		m_SimWorld.Tick();

		pChar = m_SimWorld.GetCharacterById(m_LocalId);
		if(!pChar)
		{
			pRes->m_Dead = true;
			pRes->m_Score = -1e7f + t * 100.0f;
			return;
		}
		Pos = pChar->Core()->m_Pos;
		const bool Frozen = IsFrozen(pChar);
		if(pvPath)
			pvPath->push_back(Pos);
		if(pvFrozen)
			pvFrozen->push_back(Frozen ? 1 : 0);
		if(CellAt(Pos) == CELL_DEATH)
		{
			pRes->m_Dead = true;
			pRes->m_Score = -1e7f + t * 100.0f;
			return;
		}
		if(Frozen)
		{
			pRes->m_FrozenTicks++;
			if(pRes->m_FirstFreeze < 0)
				pRes->m_FirstFreeze = t;
			SeenFrozen = true;
			if(Plan.m_Move)
				Control = true;
		}
		else if(SeenFrozen)
		{
			if(pRes->m_Unfreeze < 0)
				pRes->m_Unfreeze = t;
			if(Control && RelBase < 0)
				RelBase = t;
		}
	}

	pRes->m_EndFrozen = IsFrozen(pChar);
	const vec2 Vel = pChar->Core()->m_Vel;
	float Score = -pRes->m_FrozenTicks * 15.0f;
	if(pRes->m_EndFrozen)
		Score -= 5000.0f;
	if(CellAt(Pos) == CELL_FREEZE)
		Score -= 1500.0f;
	Score += std::min(FreezeDistAt(Pos), 5.0f) * 80.0f;
	if(FreezeDistAt(Pos + Vel * 6.0f) < 0.5f)
		Score -= 400.0f; // flying into the next freeze
	if(Plan.m_FireTick >= 0)
		Score -= 20.0f; // only shoot when it helps
	if(Plan.m_Move)
		Score -= 5.0f;
	pRes->m_Score = Score;
}

// ---------------------------------------------------------------------------------------------
// laser geometry (same bounce rules as CLaser::DoBounce)
// ---------------------------------------------------------------------------------------------

void CAutoUnfreeze::TraceLaser(vec2 From, vec2 Dir, std::vector<std::pair<vec2, vec2>> &vSegments) const
{
	vSegments.clear();
	const CTuningParams &Tuning = GameClient()->m_aTuning[g_Config.m_ClDummy];
	float Energy = (float)Tuning.m_LaserReach;
	const int BounceNum = (int)(float)Tuning.m_LaserBounceNum;
	const float BounceCost = (float)Tuning.m_LaserBounceCost;
	CCollision *pCollision = Collision();
	vec2 Pos = From;
	int Bounces = 0;
	bool ZeroLast = false;
	for(int i = 0; i < 10 && Energy >= 0.0f; i++)
	{
		const vec2 To = Pos + Dir * Energy;
		vec2 Col, Before;
		const int Res = pCollision->IntersectLine(Pos, To, &Col, &Before);
		if(!Res)
		{
			vSegments.emplace_back(Pos, To);
			break;
		}
		vSegments.emplace_back(Pos, Before);
		vec2 TempPos = Before;
		vec2 TempDir = Dir * 4.0f;
		pCollision->MovePoint(&TempPos, &TempDir, 1.0f, nullptr);
		const float Dist = distance(Pos, TempPos);
		if(Dist == 0.0f && ZeroLast)
			break;
		ZeroLast = Dist == 0.0f;
		Pos = TempPos;
		Dir = normalize(TempDir);
		Energy -= Dist + BounceCost;
		if(++Bounces > BounceNum)
			break;
	}
}

void CAutoUnfreeze::FindShots(const std::vector<vec2> &vPath, const std::vector<uint8_t> &vFrozen, vec2 Start, int FirstTick, int LastTick, int MaxShots, std::vector<SShot> &vShots, int64_t Deadline) const
{
	vShots.clear();
	const int N = (int)vPath.size();
	if(N == 0)
		return;
	LastTick = std::min(LastTick, N - 1);
	FirstTick = std::max(FirstTick, 0);
	if(FirstTick > LastTick)
		return;
	int FreezeIdx = -1;
	for(int t = FirstTick; t < N; t++)
		if(vFrozen[t])
		{
			FreezeIdx = t;
			break;
		}
	if(FreezeIdx < 0)
		return;

	const int D = BounceDelayTicks();
	std::vector<std::pair<vec2, vec2>> vSeg;
	vSeg.reserve(12);

	// one laser: 1 = hits the frozen tee, 0 = no hit, -1 = hits before the freeze (wasted)
	auto TestAngle = [&](int k, vec2 From, float Angle, int *pHitTick, float *pDist, int *pIdx) {
		TraceLaser(From, AU_AimDir(Angle), vSeg);
		// segment 0 can't hit its owner, segment i is evaluated i * D ticks after the shot
		for(size_t i = 1; i < vSeg.size(); i++)
		{
			const int T = k + (int)i * D;
			if(T - 1 >= N)
				break;
			const int IdxA = std::max(0, T - 1), IdxB = std::min(N - 1, T);
			const float DistA = AU_SegmentDistance(vSeg[i].first, vSeg[i].second, vPath[IdxA]);
			const float DistB = AU_SegmentDistance(vSeg[i].first, vSeg[i].second, vPath[IdxB]);
			if(std::min(DistA, DistB) >= AU_HIT_RADIUS)
				continue;
			const int Idx = DistA < DistB ? IdxA : IdxB;
			if(!vFrozen[Idx])
				return -1;
			*pHitTick = T;
			*pDist = std::max(DistA, DistB); // both ends inside = robust against small prediction errors
			*pIdx = Idx;
			return 1;
		}
		return 0;
	};

	constexpr int NUM_ANGLES = 72;
	auto Search = [&](int From, int To) {
		// latest ticks first: the best shots are late ones, and when the time is up we have them already
		for(int k = To; k >= From; k--)
		{
			if(BotNow() > Deadline && !vShots.empty())
				return;
			if(BotNow() > Deadline + BotFreq() / 1000) // hard limit: never more than 1 ms over the budget
				return;
			// a frozen tee can't shoot
			if(k == 0 ? m_StartFrozen : vFrozen[k - 1] != 0)
				continue;
			const vec2 ShotFrom = k == 0 ? Start : vPath[k - 1];
			for(int a = 0; a < NUM_ANGLES; a++)
			{
				const float Angle = a * 2.0f * AU_PI / NUM_ANGLES;
				int HitTick, Idx;
				float Dist;
				if(TestAngle(k, ShotFrom, Angle, &HitTick, &Dist, &Idx) != 1)
					continue;
				SShot Shot;
				Shot.m_Tick = k;
				Shot.m_Angle = Angle;
				Shot.m_HitTick = HitTick;
				// early hit = more time to get out; a hit inside freeze tiles refreezes at once (still useful for a jump)
				Shot.m_Rating = k * 3.0f - (float)(HitTick - FreezeIdx) * 1.5f - (CellAt(vPath[Idx]) == CELL_FREEZE ? 20.0f : 0.0f) - Dist * 0.4f;
				vShots.push_back(Shot);
			}
		}
	};

	// shoot as late as possible: less guessing about your movement, and no shots long before the freeze
	const int LateFirst = std::max(FirstTick, FreezeIdx - 3 * D);
	if(LateFirst <= LastTick)
		Search(LateFirst, LastTick);
	// nothing late enough: also try earlier shots (longer bounce paths), only if there is time left
	if(vShots.empty() && BotNow() < Deadline)
	{
		const int EarlyFirst = std::max(FirstTick, FreezeIdx - 6 * D);
		if(EarlyFirst < LateFirst)
			Search(EarlyFirst, std::min(LateFirst - 1, LastTick));
	}

	std::sort(vShots.begin(), vShots.end(), [](const SShot &A, const SShot &B) { return A.m_Rating > B.m_Rating; });
	// keep different shots only
	std::vector<SShot> vResult;
	for(const SShot &Shot : vShots)
	{
		bool Similar = false;
		for(const SShot &Other : vResult)
			if(Other.m_Tick == Shot.m_Tick && std::fabs(Other.m_Angle - Shot.m_Angle) < 0.15f)
				Similar = true;
		if(!Similar)
			vResult.push_back(Shot);
		if((int)vResult.size() >= MaxShots)
			break;
	}
	// refine only the few shots that are really tested: the most central hit around the coarse angle
	// (a bouncing laser amplifies every small aim / position error)
	constexpr float FINE_STEP = 0.5f * AU_PI / 180.0f;
	for(SShot &Shot : vResult)
	{
		if(BotNow() > Deadline)
			break;
		const vec2 ShotFrom = Shot.m_Tick == 0 ? Start : vPath[Shot.m_Tick - 1];
		float BestDist = 1e9f;
		float BestAngle = Shot.m_Angle;
		for(int f = -3; f <= 3; f++)
		{
			const float Fine = Shot.m_Angle + f * FINE_STEP;
			int HitTick, Idx;
			float Dist;
			if(TestAngle(Shot.m_Tick, ShotFrom, Fine, &HitTick, &Dist, &Idx) == 1 && Dist < BestDist)
			{
				BestDist = Dist;
				BestAngle = Fine;
			}
		}
		Shot.m_Angle = BestAngle;
	}
	vShots = vResult;
}

void CAutoUnfreeze::EscapePlans(vec2 Pos, std::vector<SPlan> &vPlans) const
{
	// hook points: directions where the hook grabs hookable ground, prefer up / away from freeze
	const float HookLength = GameClient()->m_aTuning[g_Config.m_ClDummy].m_HookLength;
	std::vector<std::pair<float, float>> vHooks;
	for(int a = 0; a < 32; a++)
	{
		const float Angle = a * 2.0f * AU_PI / 32.0f;
		const vec2 Dir(std::cos(Angle), std::sin(Angle));
		vec2 Col;
		const int Res = Collision()->IntersectLine(Pos, Pos + Dir * (HookLength - 12.0f), &Col, nullptr);
		if(Res != TILE_SOLID)
			continue;
		const float Rating = -Dir.y * 2.0f + std::min(FreezeDistAt(Pos + Dir * 96.0f), 4.0f) * 0.5f;
		vHooks.emplace_back(Rating, Angle);
	}
	std::sort(vHooks.begin(), vHooks.end(), [](const auto &A, const auto &B) { return A.first > B.first; });
	if(vHooks.size() > 3)
		vHooks.resize(3);

	// jumps
	for(int Dir : {-1, 0, 1})
		for(int Jump0 = 1; Jump0 >= 0; Jump0--)
			for(int Jump1 = 0; Jump1 < 2; Jump1++)
			{
				SPlan Plan;
				Plan.m_Move = true;
				Plan.m_Split = 7;
				Plan.m_aDir[0] = Plan.m_aDir[1] = Dir;
				Plan.m_aJump[0] = Jump0;
				Plan.m_aJump[1] = Jump1;
				vPlans.push_back(Plan);
			}
	// hooks
	for(const auto &[Rating, Angle] : vHooks)
	{
		const int HookDir = std::cos(Angle) > 0.2f ? 1 : (std::cos(Angle) < -0.2f ? -1 : 0);
		for(int Dir : {HookDir, 0})
			for(int Jump0 = 1; Jump0 >= 0; Jump0--)
			{
				SPlan Plan;
				Plan.m_Move = true;
				Plan.m_Split = 14;
				Plan.m_aDir[0] = Plan.m_aDir[1] = Dir;
				Plan.m_aJump[0] = Jump0;
				Plan.m_aJump[1] = !Jump0;
				Plan.m_aHook[0] = true;
				Plan.m_aHook[1] = false;
				Plan.m_aAim[0] = Plan.m_aAim[1] = Angle;
				vPlans.push_back(Plan);
				if(Dir == 0 && HookDir == 0)
					break;
			}
	}
}

// ---------------------------------------------------------------------------------------------
// teammates: shoot frozen players that are in line of sight
// ---------------------------------------------------------------------------------------------

bool CAutoUnfreeze::TeammateShot(CNetObj_PlayerInput *pInput, CCharacter *pMe)
{
	if(m_TeammateCooldown > 0)
	{
		m_TeammateCooldown--;
		return false;
	}
	CGameWorld &World = GameClient()->m_PredictedWorld;
	if(pMe->GetAttackTick() + FireDelayTicks(pMe->GetActiveWeapon()) > World.GameTick())
		return false; // not reloaded
	const vec2 MyPos = pMe->Core()->m_Pos;
	const float Reach = (float)GameClient()->m_aTuning[g_Config.m_ClDummy].m_LaserReach;
	CCharacter *pBest = nullptr;
	float BestDist = Reach - 30.0f;
	for(int i = 0; i < MAX_CLIENTS; i++)
	{
		if(i == m_LocalId)
			continue;
		CCharacter *pOther = World.GetCharacterById(i);
		if(!pOther || !IsFrozen(pOther) || pOther->Core()->m_DeepFrozen || pOther->Core()->m_LiveFrozen)
			continue;
		if(pOther->Team() != pMe->Team())
			continue;
		const vec2 OtherPos = pOther->Core()->m_Pos;
		if(CellAt(OtherPos) == CELL_FREEZE)
			continue; // would be refrozen at once
		const float Dist = distance(MyPos, OtherPos);
		if(Dist >= BestDist)
			continue;
		if(Collision()->IntersectLine(MyPos, OtherPos, nullptr, nullptr))
			continue;
		BestDist = Dist;
		pBest = pOther;
	}
	if(!pBest)
		return false;
	const vec2 Dir = pBest->Core()->m_Pos - MyPos;
	if(m_RestoreWeaponTicks <= 0 && pMe->GetActiveWeapon() != WEAPON_LASER)
		m_SavedWeapon = pMe->GetActiveWeapon();
	const bool UserSelectedWeapon = m_UserInput.m_WantedWeapon > 0 || m_UserInput.m_NextWeapon != 0 || m_UserInput.m_PrevWeapon != 0;
	if(UserSelectedWeapon)
		return false;
	m_RestoreWeaponTicks = 2;
	pInput->m_WantedWeapon = WEAPON_LASER + 1;
	if(pMe->GetActiveWeapon() != WEAPON_LASER)
	{
		// switch first, shoot in one of the next ticks. Never fire another weapon!
		SetFire(pInput, false);
		str_copy(m_aStatus, "Teammate frozen - switching to laser");
		return true;
	}
	// aim at where the teammate is in the tick the shot happens (falling / pushed tees move)
	const vec2 Lead = pBest->Core()->m_Pos + pBest->Core()->m_Vel - MyPos;
	const vec2 AimDir = length(Lead) > 0.0f ? normalize(Lead) : normalize(Dir);
	pInput->m_TargetX = (int)(AimDir.x * AU_AIM_LEN);
	pInput->m_TargetY = (int)(AimDir.y * AU_AIM_LEN);
	if(pInput->m_TargetX == 0 && pInput->m_TargetY == 0)
		pInput->m_TargetY = -1;
	SetFire(pInput, true);
	m_TeammateCooldown = 10;
	m_NumShots++;
	str_copy(m_aStatus, "Unfreezing a teammate");
	return true;
}

// ---------------------------------------------------------------------------------------------
// main
// ---------------------------------------------------------------------------------------------

void CAutoUnfreeze::OverrideInput(CNetObj_PlayerInput *pInput)
{
	m_UserInput = *pInput;
	auto GoIdle = [&]() {
		m_Mode = MODE_IDLE;
		m_HasPlan = false;
		m_RescueTicks = 0;
		m_ArmedTicks = 0;
		m_WeaponSwitchWaitTicks = 0;
	};

	if(!IsEnabled())
	{
		GoIdle();
		m_vDebugPath.clear();
		m_vDebugLaser.clear();
		PassThrough(pInput);
		str_copy(m_aStatus, g_Config.m_ClUnfreezeBot ? "Waiting for the game" : "Off");
		return;
	}
	if(!m_MapReady || m_Width != Collision()->GetWidth() || m_Height != Collision()->GetHeight())
		AnalyzeMap();
	if(!m_MapReady)
	{
		PassThrough(pInput);
		str_copy(m_aStatus, "Map not analysed yet");
		return;
	}

	m_LocalId = GameClient()->m_Snap.m_LocalClientId;
	CGameWorld &PredictedWorld = GameClient()->m_PredictedWorld;
	CCharacter *pReal = PredictedWorld.GetCharacterById(m_LocalId);
	if(!GameClient()->Predict() || !pReal)
	{
		GoIdle();
		PassThrough(pInput);
		str_copy(m_aStatus, "Prediction unavailable (enable cl_predict)");
		return;
	}
	if(!pReal->GetWeaponGot(WEAPON_LASER))
	{
		GoIdle();
		PassThrough(pInput);
		str_copy(m_aStatus, "No laser - pick up a laser first");
		return;
	}

	const bool UserSelectedWeapon = m_UserInput.m_WantedWeapon > 0 || m_UserInput.m_NextWeapon != 0 || m_UserInput.m_PrevWeapon != 0;
	if(UserSelectedWeapon)
	{
		m_RestoreWeaponTicks = 0;
		m_SavedWeapon = -1;
		m_WeaponSwitchWaitTicks = 0;
	}
	else if(m_Mode == MODE_IDLE && m_RestoreWeaponTicks <= 0)
	{
		if(pReal->GetActiveWeapon() >= 0 && pReal->GetActiveWeapon() < NUM_WEAPONS && pReal->GetActiveWeapon() != WEAPON_LASER)
			m_SavedWeapon = pReal->GetActiveWeapon();
	}

	const int64_t Start = BotNow();
	const float BudgetMs = (float)std::clamp(g_Config.m_ClUnfreezeBudget, 1, 30);
	auto ElapsedMs = [&]() { return (BotNow() - Start) * 1000.0f / BotFreq(); };

	const vec2 Pos = pReal->Core()->m_Pos;
	const vec2 Vel = pReal->Core()->m_Vel;
	const bool Frozen = IsFrozen(pReal);
	const bool Hopeless = pReal->Core()->m_DeepFrozen || pReal->Core()->m_LiveFrozen;
	const int Lookahead = std::clamp(g_Config.m_ClUnfreezeLookahead, 10, 60);

	m_LaserInFlight = false;
	for(CEntity *pEnt = PredictedWorld.FindFirst(CGameWorld::ENTTYPE_LASER); pEnt; pEnt = pEnt->TypeNext())
		if(static_cast<CLaser *>(pEnt)->GetOwner() == m_LocalId)
			m_LaserInFlight = true;

	// unfrozen by our laser -> rescue (take over) or give control back
	if(m_WasFrozen && !Frozen && m_Mode == MODE_ARMED)
	{
		m_NumRescues++;
		if(g_Config.m_ClUnfreezeTakeover)
		{
			m_Mode = MODE_RESCUE;
			m_RescueTicks = 0;
		}
		else
		{
			GoIdle();
			PassThrough(pInput);
			m_WasFrozen = Frozen;
			return;
		}
	}
	m_WasFrozen = Frozen;
	if(Hopeless || (Frozen && !m_LaserInFlight))
	{
		// frozen and no laser on its way: nothing we can do (a frozen tee can't shoot)
		if(m_Mode != MODE_IDLE)
			GoIdle();
		PassThrough(pInput);
		str_copy(m_aStatus, Hopeless ? "Deep / live frozen - laser can't help" : "Frozen, no laser on its way");
		return;
	}

	// cheap early out: no freeze can be reached within the look-ahead -> no simulation at all
	if(m_Mode == MODE_IDLE)
	{
		const float ReachTiles = 2.5f + (length(Vel) * Lookahead + 0.25f * Lookahead * Lookahead) / 32.0f;
		if(FreezeDistAt(Pos) > ReachTiles)
		{
			if(g_Config.m_ClUnfreezeTeammates && TeammateShot(pInput, pReal))
				return;
			PassThrough(pInput);
			str_format(m_aStatus, sizeof(m_aStatus), "Watching | shots %d | rescues %d", m_NumShots, m_NumRescues);
			m_vDebugPath.clear();
			m_vDebugLaser.clear();
			return;
		}
	}

	// base world: only what matters near us
	BotDetachedCopy(m_BaseWorld, PredictedWorld, true);
	for(int i = 0; i < MAX_CLIENTS; i++)
		if(i != m_LocalId)
			if(CCharacter *pOther = m_BaseWorld.GetCharacterById(i))
				if(distance(pOther->Core()->m_Pos, Pos) > 800.0f)
					pOther->Destroy();
	for(int Type : {(int)CGameWorld::ENTTYPE_PROJECTILE, (int)CGameWorld::ENTTYPE_PICKUP})
	{
		CEntity *pNext = nullptr;
		for(CEntity *pEnt = m_BaseWorld.FindFirst(Type); pEnt; pEnt = pNext)
		{
			pNext = pEnt->TypeNext();
			if(distance(pEnt->GetPos(), Pos) > 800.0f)
				pEnt->Destroy();
		}
	}
	m_BaseWorld.m_WorldConfig.m_PredictWeapons = true;
	m_BaseWorld.m_WorldConfig.m_PredictTiles = true;
	m_BaseWorld.m_WorldConfig.m_PredictEvents = false;
	if(!m_BaseWorld.m_WorldConfig.m_PredictFreeze)
		m_BaseWorld.m_WorldConfig.m_PredictFreeze = 1;
	CCharacter *pBase = m_BaseWorld.GetCharacterById(m_LocalId);
	if(!pBase)
	{
		PassThrough(pInput);
		return;
	}

	m_StartFrozen = Frozen;
	{
		const int Cur = (m_UserInput.m_Fire + m_FireOffset) & INPUT_STATE_MASK;
		m_FireBase = (Cur & 1) ? ((Cur + 1) & INPUT_STATE_MASK) : Cur;
	}
	const int CurWeap = pReal->GetActiveWeapon();
	const int ReloadRemaining = std::max(pReal->GetReloadTimer(), pBase->GetReloadTimer());
	const int AttackElapsed = pBase->GetAttackTick() + FireDelayTicks(CurWeap) - m_BaseWorld.GameTick();
	const int ReadyTick = std::max(ReloadRemaining, std::max(0, AttackElapsed));
	// the switch to the laser needs 2 ticks if currently holding a different weapon
	const int FirstShotTick = ReadyTick + (CurWeap == WEAPON_LASER ? 0 : 2);
	if(m_Mode == MODE_RESCUE)
		m_RescueTicks++;
	if(m_Mode == MODE_ARMED)
		m_ArmedTicks++;

	// 1. what happens if we do nothing?
	SPlan None;
	SResult BaseRes;
	std::vector<vec2> vBasePath;
	std::vector<uint8_t> vBaseFrozen;
	Simulate(None, false, m_Mode == MODE_IDLE ? Lookahead : Lookahead + 40, &BaseRes, &vBasePath, &vBaseFrozen);
	int NumSims = 1;
	const bool FreezeComing = BaseRes.m_FirstFreeze >= 0 && BaseRes.m_FirstFreeze <= Lookahead;

	if(m_Mode == MODE_RESCUE)
	{
		const bool Safe = !Frozen && BaseRes.m_FirstFreeze < 0 && FreezeDistAt(Pos) > 1.0f;
		if((Safe && m_RescueTicks > 6) || m_RescueTicks > 150)
		{
			GoIdle();
			PassThrough(pInput);
			str_copy(m_aStatus, "Escaped - control is yours again");
			return;
		}
	}
	else if(m_Mode == MODE_ARMED)
	{
		// the danger is gone (you changed your way) and nothing is flying: stand down
		if((!FreezeComing && !m_LaserInFlight && !Frozen) || m_ArmedTicks > 200)
		{
			GoIdle();
			PassThrough(pInput);
			return;
		}
	}
	else // idle
	{
		if(!FreezeComing)
		{
			if(g_Config.m_ClUnfreezeTeammates && TeammateShot(pInput, pReal))
				return;
			PassThrough(pInput);
			str_format(m_aStatus, sizeof(m_aStatus), "Watching | shots %d | rescues %d", m_NumShots, m_NumRescues);
			if(g_Config.m_ClUnfreezeDebug)
			{
				m_vDebugPath = vBasePath;
				m_vDebugLaser.clear();
			}
			return;
		}
	}
	const bool InRescue = m_Mode == MODE_RESCUE;

	// longer path for the shot search: the laser has to arrive after the freeze
	const int Horizon = InRescue ? 60 : std::min(100, (BaseRes.m_FirstFreeze >= 0 ? BaseRes.m_FirstFreeze : Lookahead) + 40);
	if((int)vBasePath.size() < Horizon)
	{
		Simulate(None, false, Horizon, &BaseRes, &vBasePath, &vBaseFrozen);
		NumSims++;
	}

	float BestScore = -1e9f;
	SPlan Best;
	SResult BestRes;
	bool Found = false;
	SResult Res;
	auto Eval = [&](const SPlan &Plan, float Bonus) {
		Simulate(Plan, InRescue && Plan.m_Move, Horizon, &Res, nullptr, nullptr);
		NumSims++;
		const float Score = Res.m_Score + Bonus;
		if(Score > BestScore)
		{
			BestScore = Score;
			Best = Plan;
			BestRes = Res;
			Found = true;
		}
	};
	auto OutOfTime = [&](float Factor) { return NumSims > 2 && ElapsedMs() > BudgetMs * Factor; };

	// 2. last tick's plan first. If it still works we don't search again (no lag, no jitter)
	bool WarmGood = false;
	if(m_HasPlan)
	{
		SPlan Warm = m_Plan;
		ShiftPlan(Warm, InRescue && !Frozen);
		if(Warm.m_FireTick < 0 || Warm.m_FireTick >= FirstShotTick)
		{
			Eval(Warm, 25.0f);
			WarmGood = !Res.m_Dead && !Res.m_EndFrozen && (Res.m_Unfreeze >= 0 || Res.m_FrozenTicks == 0);
		}
	}

	std::vector<SPlan> vMoves;
	vMoves.push_back(None); // your own movement
	if(g_Config.m_ClUnfreezeTakeover)
	{
		vec2 EscapeFrom = Pos;
		if(!InRescue && BaseRes.m_FirstFreeze >= 0 && !vBasePath.empty())
			EscapeFrom = vBasePath[std::min<int>(BaseRes.m_FirstFreeze + 8, (int)vBasePath.size() - 1)];
		EscapePlans(EscapeFrom, vMoves);
	}

	// movement only: a laser is already on its way, or we are escaping
	if(!WarmGood && (InRescue || m_LaserInFlight))
		for(const SPlan &Move : vMoves)
		{
			if(OutOfTime(1.0f))
				break;
			Eval(Move, 0.0f);
		}

	// a new shot along your current way
	if(m_SearchCooldown > 0)
		m_SearchCooldown--;
	else if(!WarmGood && !InRescue && !m_LaserInFlight && !Frozen && BaseRes.m_FirstFreeze >= 0 && FirstShotTick <= BaseRes.m_FirstFreeze)
	{
		std::vector<SShot> vShots;
		const int64_t Deadline = Start + (int64_t)(BudgetMs * 0.5f * BotFreq() / 1000.0f);
		FindShots(vBasePath, vBaseFrozen, Pos, FirstShotTick, BaseRes.m_FirstFreeze - 1, 8, vShots, Deadline);
		bool AnyUnfreeze = false;
		for(const SShot &Shot : vShots)
		{
			for(size_t m = 0; m < vMoves.size(); m++)
			{
				if(OutOfTime(1.0f))
					break;
				SPlan Plan = vMoves[m];
				Plan.m_FireTick = Shot.m_Tick;
				Plan.m_FireAngle = Shot.m_Angle;
				Eval(Plan, 0.0f);
				if(Res.m_Unfreeze >= 0)
					AnyUnfreeze = true;
				if(m == 0 && Res.m_Unfreeze < 0)
					break; // this shot doesn't unfreeze at all, other movement won't change that
			}
			if(OutOfTime(1.0f))
				break;
		}
		// nothing works: the next tick gives almost the same result, skip it (no lag in hopeless spots)
		if(!AnyUnfreeze)
			m_SearchCooldown = 1;
	}

	// escaping but the best way still ends in freeze: plan the next shot (laser is reloaded by then)
	if(InRescue && Found && !Frozen && Best.m_FireTick < 0 && BestRes.m_FirstFreeze >= 0 && FirstShotTick <= BestRes.m_FirstFreeze && !OutOfTime(1.0f))
	{
		std::vector<vec2> vPath;
		std::vector<uint8_t> vFrozenPath;
		SResult Tmp;
		const SPlan MoveOnly = Best;
		Simulate(MoveOnly, MoveOnly.m_Move, Horizon, &Tmp, &vPath, &vFrozenPath);
		NumSims++;
		std::vector<SShot> vNext;
		FindShots(vPath, vFrozenPath, Pos, FirstShotTick, Tmp.m_FirstFreeze - 1, 4, vNext, Start + (int64_t)(BudgetMs * 1.2f * BotFreq() / 1000.0f));
		for(const SShot &Shot : vNext)
		{
			if(OutOfTime(1.5f))
				break;
			SPlan Plan = MoveOnly;
			Plan.m_FireTick = Shot.m_Tick;
			Plan.m_FireAngle = Shot.m_Angle;
			Eval(Plan, 0.0f);
		}
	}

	// 3. decide
	const bool Helps = Found && BestScore > BaseRes.m_Score + 50.0f;
	if(!Found || (!Helps && !InRescue && !m_LaserInFlight))
	{
		if(m_Mode == MODE_ARMED && !m_LaserInFlight)
			GoIdle();
		m_HasPlan = false;
		PassThrough(pInput);
		str_format(m_aStatus, sizeof(m_aStatus), "Freeze in %d ticks - no unfreezing shot found (%d sims)", BaseRes.m_FirstFreeze, NumSims);
		return;
	}

	m_Plan = Best;
	m_HasPlan = true;
	if(m_Mode == MODE_IDLE)
	{
		m_Mode = MODE_ARMED;
		m_ArmedTicks = 0;
		if(pReal->GetActiveWeapon() != WEAPON_LASER)
			m_SavedWeapon = pReal->GetActiveWeapon();
	}

	const bool ControlNow = Best.m_Move && InRescue;
	if(!ControlNow && Best.m_FireTick > 1)
	{
		// the shot is planned for later: don't touch movement/aim yet, but start laser switch when close!
		PassThrough(pInput);
		if(Best.m_FireTick <= 2 && CurWeap != WEAPON_LASER && !UserSelectedWeapon)
			pInput->m_WantedWeapon = WEAPON_LASER + 1;
	}
	else if(!ControlNow && Best.m_FireTick == 1)
	{
		// 1 tick before firing: ensure switch to laser is requested, DO NOT fire, DO NOT aim yet!
		PassThrough(pInput);
		if(CurWeap != WEAPON_LASER && !UserSelectedWeapon)
			pInput->m_WantedWeapon = WEAPON_LASER + 1;
	}
	else if(Best.m_FireTick == 0)
	{
		if(Frozen)
		{
			// Already frozen: cannot shoot laser to unfreeze self
			GoIdle();
			PassThrough(pInput);
		}
		else if(CurWeap != WEAPON_LASER)
		{
			// Weapon is not laser yet: NEVER shoot with another weapon (grenade, hammer, etc.)!
			// DO NOT override aim! Keep user aim completely untouched!
			m_WeaponSwitchWaitTicks++;
			if(m_WeaponSwitchWaitTicks <= 3 && !UserSelectedWeapon)
			{
				PassThrough(pInput);
				pInput->m_WantedWeapon = WEAPON_LASER + 1;
				m_Plan.m_FireTick = 1;
			}
			else
			{
				// Switch failed or timed out: abort plan safely
				GoIdle();
				PassThrough(pInput);
			}
		}
		else
		{
			// Confirmed: holding laser, not frozen, tick 0! Shoot!
			CNetObj_PlayerInput Out;
			BuildInput(Best, 0, ControlNow, 0, &Out);
			Out.m_TargetX = AU_AimX(Best.m_FireAngle);
			Out.m_TargetY = AU_AimY(Best.m_FireAngle);
			SetFire(&Out, true);
			m_NumShots++;
			m_LaserInFlight = true;
			m_HasPlan = false;
			m_WeaponSwitchWaitTicks = 0;
			if(!g_Config.m_ClUnfreezeTakeover && m_SavedWeapon >= 0 && m_SavedWeapon != WEAPON_LASER)
				m_RestoreWeaponTicks = 1;
			*pInput = Out;
		}
	}
	else if(ControlNow)
	{
		CNetObj_PlayerInput Out;
		BuildInput(Best, 0, true, 0, &Out);
		SetFire(&Out, false);
		*pInput = Out;
	}
	else
	{
		PassThrough(pInput);
	}

	if(g_Config.m_ClUnfreezeDebug)
	{
		SResult Tmp;
		Simulate(Best, InRescue && Best.m_Move, Horizon, &Tmp, &m_vDebugPath, nullptr);
		m_vDebugLaser.clear();
		if(Best.m_FireTick >= 0 && !m_vDebugPath.empty())
		{
			const vec2 From = Best.m_FireTick == 0 ? Pos : m_vDebugPath[std::min<int>(Best.m_FireTick - 1, (int)m_vDebugPath.size() - 1)];
			TraceLaser(From, AU_AimDir(Best.m_FireAngle), m_vDebugLaser);
		}
	}

	const char *pMode = InRescue ? "ESCAPING" : (Best.m_FireTick >= 0 ? "SHOT PLANNED" : "LASER ON ITS WAY");
	str_format(m_aStatus, sizeof(m_aStatus), "%s | shot in %d | unfreeze at +%d | %d sims %.1f ms | shots %d rescues %d",
		pMode, Best.m_FireTick, BestRes.m_Unfreeze, NumSims, ElapsedMs(), m_NumShots, m_NumRescues);
}

void CAutoUnfreeze::OnRender()
{
	if(!g_Config.m_ClUnfreezeDebug || !IsEnabled())
		return;
	const CCamera &Camera = GameClient()->m_Camera;
	Graphics()->MapScreenToInterface(Camera.m_Center.x, Camera.m_Center.y, Camera.m_Zoom);
	Graphics()->TextureClear();
	std::vector<IGraphics::CLineItem> vLines;
	if(m_vDebugPath.size() >= 2)
	{
		Graphics()->LinesBegin();
		Graphics()->SetColor(0.3f, 0.8f, 1.0f, 0.9f);
		for(size_t i = 1; i < m_vDebugPath.size(); i++)
			vLines.emplace_back(m_vDebugPath[i - 1], m_vDebugPath[i]);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	}
	if(!m_vDebugLaser.empty())
	{
		vLines.clear();
		Graphics()->LinesBegin();
		Graphics()->SetColor(1.0f, 0.25f, 0.25f, 0.9f);
		for(const auto &[A, B] : m_vDebugLaser)
			vLines.emplace_back(A, B);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	}
	if(CCharacter *pChar = GameClient()->m_PredictedWorld.GetCharacterById(GameClient()->m_Snap.m_LocalClientId))
	{
		const vec2 Pos = pChar->Core()->m_Pos;
		TextRender()->TextColor(0.3f, 0.8f, 1.0f, 1.0f);
		TextRender()->Text(Pos.x - 60.0f, Pos.y + 40.0f, 10.0f, m_aStatus);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
}
