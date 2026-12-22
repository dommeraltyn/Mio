#ifndef GAME_CLIENT_COMPONENTS_MIO_COMBAT_SEARCH_H
#define GAME_CLIENT_COMPONENTS_MIO_COMBAT_SEARCH_H
#include <game/client/prediction/freeze_utils.h>
#include <base/system.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

namespace MioCombat
{
constexpr int STEPS = 9, STEP_TICKS = 3;
struct SStep { int m_Dir = 0, m_Jump = 0, m_Hook = 0, m_Fire = 0; float m_Aim = 0; };
using TPlan = std::array<SStep, STEPS>;

// Multi-source hazard BFS: walls stop propagation. Local bounds
// include both combatants plus the full 20-tile scoring horizon.
struct SField
{
	int m_X = 0, m_Y = 0, m_W = 0, m_H = 0;
	bool m_HasHazard = false;
	std::vector<int> m_Danger, m_Thaw;
	void Build(CGameWorld &World, int Id, vec2 Me, vec2 Enemy)
	{
		auto *pCol = World.Collision();
		m_X = std::max(0, int(std::min(Me.x, Enemy.x) / 32) - 21);
		m_Y = std::max(0, int(std::min(Me.y, Enemy.y) / 32) - 21);
		m_W = std::min(pCol->GetWidth(), int(std::max(Me.x, Enemy.x) / 32) + 22) - m_X;
		m_H = std::min(pCol->GetHeight(), int(std::max(Me.y, Enemy.y) / 32) + 22) - m_Y;
		if(m_W <= 0 || m_H <= 0) { m_W = m_H = 0; return; }
		std::vector<unsigned char> Solid(m_W * m_H);
		m_Danger.assign(m_W * m_H, 1000000); m_Thaw = m_Danger;
		std::vector<int> Danger, Thaw;
		for(int y = 0; y < m_H; ++y) for(int x = 0; x < m_W; ++x)
		{
			const int Index = (m_Y + y) * pCol->GetWidth() + m_X + x, i = y * m_W + x;
			const int Game = pCol->GetTileIndex(Index), Front = pCol->GetFrontTileIndex(Index);
			Solid[i] = Game == TILE_SOLID || Game == TILE_NOHOOK || Front == TILE_SOLID || Front == TILE_NOHOOK;
			if(FreezePrediction::At(World, Id, vec2((m_X + x) * 32.f + 16, (m_Y + y) * 32.f + 16)) || Game == TILE_DEATH || Front == TILE_DEATH)
				{ m_Danger[i] = 0; Danger.push_back(i); }
			if(Game == TILE_UNFREEZE || Front == TILE_UNFREEZE) { m_Thaw[i] = 0; Thaw.push_back(i); }
		}
		m_HasHazard = !Danger.empty();
		auto Flood = [&](std::vector<int> &Dist, std::vector<int> &Queue) {
			for(size_t q = 0; q < Queue.size(); ++q)
			{
				const int i = Queue[q], x = i % m_W, y = i / m_W;
				if(Dist[i] >= 20) continue;
				for(auto D : {ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1)})
				{
					const int nx = x + D.x, ny = y + D.y;
					if(nx < 0 || ny < 0 || nx >= m_W || ny >= m_H) continue;
					const int ni = ny * m_W + nx;
					if(!Solid[ni] && Dist[ni] > Dist[i] + 1) { Dist[ni] = Dist[i] + 1; Queue.push_back(ni); }
				}
			}
		};
		Flood(m_Danger, Danger); Flood(m_Thaw, Thaw);
	}
	float Near(vec2 Pos, bool Thaw = false) const
	{
		const int x = int(std::floor(Pos.x / 32)) - m_X, y = int(std::floor(Pos.y / 32)) - m_Y;
		if(x < 0 || y < 0 || x >= m_W || y >= m_H) return 0;
		const int d = (Thaw ? m_Thaw : m_Danger)[y * m_W + x];
		return d >= 20 ? 0.f : (20.f - d) / 20.f;
	}
	int HazardDir(vec2 Enemy, int Toward) const
	{
		float Best = 0; int Dir = Toward;
		for(int a : {0, 1, 3, 4, 5, 7})
		{
			const vec2 D = direction(a * pi / 4.f);
			const float N = Near(Enemy + D * 96.f);
			if(N > Best) { Best = N; Dir = D.x > 0 ? 1 : -1; }
		}
		return Dir;
	}
};

inline vec2 RopeIntercept(CCollision &Collision, vec2 From, const CCharacter &Enemy, float HookLength, float HookSpeed)
{
	vec2 Result = Enemy.Core()->m_Pos;
	for(int Iter = 0; Iter < 2; ++Iter)
	{
		const float T = std::clamp((distance(Result, From) - 42.f - HookSpeed / 2) / std::max(1.f, HookSpeed), 0.f, HookLength / std::max(1.f, HookSpeed));
		Result = Enemy.Core()->m_Pos; vec2 Velocity = Enemy.Core()->m_Vel;
		for(float Left = T; Left > 0; Left -= 1)
		{
			vec2 Move = Velocity * std::min(1.f, Left);
			Collision.MoveBox(&Result, &Move, vec2(28, 28), vec2(0, 0));
			if(Left >= 1) Velocity = Move;
		}
	}
	return Result;
}
inline bool HammerWouldHit(vec2 Me, vec2 Enemy, vec2 Velocity, vec2 Aim)
{
	if(length(Aim) < .001f) return false;
	const vec2 Start = Me + normalize(Aim) * 21.f;
	return distance(Enemy, Start) < 42.f || distance(Enemy + Velocity * 2.f, Start) < 42.f;
}
inline int FireCounter(int Previous, bool Press)
{
	return (Press ? (Previous & 1 ? Previous + 2 : Previous + 1) : (Previous & 1 ? Previous + 1 : Previous)) & INPUT_STATE_MASK;
}

inline std::vector<TPlan> SeedPlans(int Toward, int HazardDir, bool Holding, bool ThrowNear, float Bearing = 0.f)
{
	std::vector<TPlan> Out;
	auto Add = [&](auto Fn) { TPlan P; for(int s = 0; s < STEPS; ++s) P[s] = Fn(s); Out.push_back(P); };
	// Opening plans, hook seeds, then timed throw/release lines.
	Add([&](int) { return SStep{Holding ? HazardDir : Toward, 0, 1, 0, 0}; });
	Add([&](int s) { return SStep{Toward, 0, 0, s >= 1, 0}; });
	Add([&](int s) { return SStep{s < 3 ? Toward : HazardDir, s == 2, s >= 2, s > 5, 0}; });
	Add([&](int s) { return SStep{HazardDir, 0, s >= 1 && s < 4.5f, s >= 4.5f && s < 7.5f, 0}; });
	Add([&](int s) { return SStep{Toward, s % 6 == 0, 0, s > 2, 0}; });
	Add([&](int s) { return SStep{-Toward, 0, s < 3, 0, 0}; });
	Add([&](int s) { return SStep{Toward, s == 0, 1, 0, -pi / 2 + .4f * Toward - Bearing}; });
	Add([&](int) { return SStep{-Toward, 0, 0, 0, 0}; });
	Add([&](int) { return SStep{}; });
	if(ThrowNear)
		for(int Dir : {-1, 1})
		{
			for(int Release : {2, 3, 6, 9}) Add([&](int s) { return SStep{Dir, 0, s < Release, 0, 0}; });
			Add([&](int s) { return SStep{Dir, s == 1, s < 4, 0, 0}; });
			Add([&](int s) { return SStep{Dir, 0, s < 3, s >= 3, 0}; });
		}
	// Airborne hook plans: swing one way, reverse, release on a later beat.
	if(ThrowNear)
	{
		const std::array<ivec2, 4> Chains = {ivec2(6, 10), ivec2(8, 12), ivec2(8, 14), ivec2(11, 16)};
		std::vector<TPlan> Air;
		for(size_t i = 0; i < Chains.size(); ++i)
			for(int Jump : {0, 1})
			{
				if(Jump && i < 2) continue;
				TPlan P;
				for(int g = 0; g < STEPS; ++g) P[g] = {g * 3 < Chains[i].x ? HazardDir : -HazardDir, Jump && g == 1, g * 3 < Chains[i].y, 0, 0};
				Air.push_back(P);
			}
		if(Holding && !Air.empty()) Out.insert(Out.begin() + 1, Air[3]);
		Out.insert(Out.end(), Air.begin(), Air.end());
	}
	return Out;
}

struct SRng
{
	uint32_t m_State;
	float Float() { m_State = m_State * 1664525u + 1013904223u; return float(m_State >> 8) / 16777216.f; }
	float Gaussian() { return std::sqrt(-2.f * std::log(std::max(.000001f, Float()))) * std::cos(2.f * pi * Float()); }
};
struct SDistribution
{
	struct SSlot { float m_Left = .28f, m_Right = .28f, m_Jump = .12f, m_Hook = .6f, m_Fire = .3f, m_Aim = 0, m_Spread = .9f; };
	std::array<SSlot, STEPS> m_Slots{};
	TPlan Sample(SRng &Rng) const
	{
		TPlan P;
		for(int s = 0; s < STEPS; ++s)
		{
			const auto &D = m_Slots[s]; const float r = Rng.Float();
			P[s] = {r < D.m_Left ? -1 : r < D.m_Left + D.m_Right ? 1 : 0,
				Rng.Float() < D.m_Jump, Rng.Float() < D.m_Hook, Rng.Float() < D.m_Fire,
				D.m_Aim + Rng.Gaussian() * D.m_Spread};
		}
		return P;
	}
	void Refit(const std::vector<TPlan> &Elite)
	{
		if(Elite.empty()) return;
		for(int s = 0; s < STEPS; ++s)
		{
			float Left = 0, Right = 0, Jump = 0, Hook = 0, Fire = 0, X = 0, Y = 0;
			for(const auto &P : Elite) { const auto &a = P[s]; Left += a.m_Dir < 0; Right += a.m_Dir > 0;
				Jump += a.m_Jump; Hook += a.m_Hook; Fire += a.m_Fire; X += std::cos(a.m_Aim); Y += std::sin(a.m_Aim); }
			const float N = Elite.size(); auto &D = m_Slots[s];
			D.m_Left = .1f + .8f * Left / N; D.m_Right = .1f + .8f * Right / N;
			D.m_Jump = .05f + .9f * Jump / N; D.m_Hook = .05f + .9f * Hook / N; D.m_Fire = .05f + .9f * Fire / N;
			D.m_Aim = std::atan2(Y / N, X / N); D.m_Spread = std::max(.25f, D.m_Spread * .7f);
		}
	}
};


// Passive landing forecast: passive landing with native collision and
// tuning, returning a time-discounted terminal hazard estimate. Teleports are
// deliberately inconclusive rather than guessed.
inline float LandingHazard(CGameWorld &World, int Id)
{
	const auto *pChar = World.GetCharacterById(Id); if(!pChar) return 1;
	auto *pCol = World.Collision(); vec2 Pos = pChar->Core()->m_Pos, Vel = pChar->Core()->m_Vel;
	for(int t = 0; t < 60; ++t)
	{
		if(Pos.x < 0 || Pos.y < 0 || Pos.x >= pCol->GetWidth() * 32.f || Pos.y >= pCol->GetHeight() * 32.f) return 1;
		const int Index = pCol->GetPureMapIndex(Pos);
		if(pCol->IsTeleport(Index) || pCol->IsEvilTeleport(Index) || pCol->IsCheckTeleport(Index) || pCol->IsCheckEvilTeleport(Index)) return 0;
		if(FreezePrediction::At(World, Id, Pos) || pCol->GetTileIndex(Index) == TILE_DEATH || pCol->GetFrontTileIndex(Index) == TILE_DEATH) return 1.f - t / 60.f;
		const bool Grounded = pCol->CheckPoint(Pos + vec2(-13, 15)) || pCol->CheckPoint(Pos + vec2(13, 15));
		if(Grounded && Vel.y >= 0) return 0;
		Vel.y += float(pChar->Core()->m_Tuning.m_Gravity);
		Vel.x *= float(pChar->Core()->m_Tuning.m_AirFriction);
		const vec2 Before = Pos;
		pCol->MoveBox(&Pos, &Vel, vec2(28, 28), vec2(0, 0));
		if(FreezePrediction::Touches(World, Id, Before, Pos, 0.f)) return 1.f - t / 60.f;
	}
	return 0;
}
inline float TargetPriority(float Distance, bool HooksUs, bool Held, bool Current, bool RecentAttack)
{
	float Score = -.25f * Distance;
	if(HooksUs) Score += 1000;
	if(Held) Score += 800;
	if(RecentAttack && Distance < 500) Score += 500;
	if(Current) Score += Distance <= 420 ? 400 : 400 * std::max(0.f, 1.f - (Distance - 420) / 400);
	return Score;
}
inline bool Standable(CGameWorld &World, int Id, int x, int y)
{
	auto *pCol = World.Collision();
	if(x < 0 || y < 0 || x >= pCol->GetWidth() || y + 1 >= pCol->GetHeight()) return false;
	const vec2 Pos(x * 32.f + 16, y * 32.f + 16);
	const int i = pCol->GetPureMapIndex(Pos), Game = pCol->GetTileIndex(i), Front = pCol->GetFrontTileIndex(i);
	return !pCol->CheckPoint(Pos) && !FreezePrediction::At(World, Id, Pos) && Game != TILE_DEATH && Front != TILE_DEATH && pCol->CheckPoint(Pos + vec2(0, 32));
}
// Guard spots accepted only for the matching named map,
// dimensions and standable collision geometry. This does not teleport a tee.
inline bool GuardGoal(CGameWorld &World, int Id, const char *pMapName, vec2 &Goal)
{
	auto *pCol = World.Collision();
	int dxLeft = 0, dxRight = 0, dy = 0;
	if(str_comp_nocase(pMapName, "Copy Love Box") == 0 && pCol->GetWidth() == 387 && pCol->GetHeight() == 250) {}
	else if(str_comp_nocase(pMapName, "Copy Love Box JoniTee") == 0 && pCol->GetWidth() == 600 && pCol->GetHeight() == 600) { dxLeft = dxRight = 182; dy = 212; }
	else if(str_comp_nocase(pMapName, "Copy The Box TF") == 0 && pCol->GetWidth() == 650 && pCol->GetHeight() == 400) { dxLeft = 175; dxRight = 177; dy = 28; }
	else return false;
	const std::array<ivec2, 6> Spots = {ivec2(83 + dxLeft, 79 + dy), ivec2(94 + dxLeft, 84 + dy), ivec2(101 + dxLeft, 84 + dy),
		ivec2(151 + dxRight, 79 + dy), ivec2(140 + dxRight, 84 + dy), ivec2(133 + dxRight, 84 + dy)};
	for(const auto &P : Spots) if(!Standable(World, Id, P.x, P.y)) return false;
	const auto *pMe = World.GetCharacterById(Id); if(!pMe) return false;
	float Best = 1e30f;
	for(const auto &P : Spots)
	{
		const vec2 Pos(P.x * 32.f + 16, P.y * 32.f + 16);
		const float Score = distance(pMe->Core()->m_Pos, Pos);
		if(Score < Best) { Best = Score; Goal = Pos; }
	}
	return true;
}
inline float ScoreTick(CGameWorld &World, int Id, int Target, const SField &Field, float EnemyStart, float &EnemyPrevious, const vec2 *pGoal)
{
	const auto *pMe = World.GetCharacterById(Id), *pEnemy = World.GetCharacterById(Target);
	if(!pMe) return -1000;
	float Score = 0;
	const bool Frozen = FreezePrediction::Frozen(*pMe);
	if(Frozen) Score -= .5f * 1.5f;
	const auto &Me = *pMe->Core(); const float OwnNear = Field.Near(Me.m_Pos);
	if(Frozen) Score += .08f * Field.Near(Me.m_Pos, true);
	if(!Frozen && OwnNear > .55f) Score -= .6f * (OwnNear - .55f);
	if(Me.m_Input.m_Direction && std::abs(Me.m_Vel.x) < .2f && !Frozen) Score -= .05f;
	if((Me.m_Jumped & 2) && !Frozen) Score -= .15f * OwnNear;
	if(pEnemy)
	{
		const auto &En = *pEnemy->Core(); const bool EnemyFrozen = FreezePrediction::Frozen(*pEnemy);
		if(EnemyFrozen) { Score += .5f; Score -= .06f * Field.Near(En.m_Pos, true); }
		if(Me.HookedPlayer() == Target) Score += .08f;
		if(En.HookedPlayer() == Id) Score -= .08f * .75f;
		const float Near = Field.Near(En.m_Pos);
		if(Near > std::max(.3f, EnemyStart)) Score += 2.f * (Near - std::max(.3f, EnemyStart));
		if(Me.HookedPlayer() == Target && !EnemyFrozen && Near > EnemyPrevious) Score += .5f * (Near - EnemyPrevious);
		EnemyPrevious = Near;
		Score -= .06f * std::max(0.f, distance(Me.m_Pos, En.m_Pos) - 250.f) / 32.f;
	}
	else if(Target >= 0) Score += 15.f;
	if(pGoal) Score -= .35f * distance(Me.m_Pos, *pGoal) / 32.f;
	return Score;
}
}
#endif
