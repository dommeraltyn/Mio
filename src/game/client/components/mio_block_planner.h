// Native physics combat planner.
#ifndef GAME_CLIENT_COMPONENTS_MIO_BLOCK_PLANNER_H
#define GAME_CLIENT_COMPONENTS_MIO_BLOCK_PLANNER_H

#include "mio_block_planner_state.h"
#include "mio_combat_search.h"
#include <base/time.h>
#include <game/client/prediction/freeze_utils.h>
#include <array>
#include <vector>

namespace MioBlock
{

inline void Copy(CGameWorld &To, CGameWorld &From, int Id)
{
	To.CopyWorldClean(&From);
	To.m_LocalClientId = Id;
	To.m_WorldConfig.m_PredictTiles = true;
	To.m_WorldConfig.m_PredictWeapons = true;
	To.m_WorldConfig.m_PredictFreeze = true;
	To.m_WorldConfig.m_PredictEvents = false;
	To.m_PredictedEvents.clear();
}

inline bool Step(CGameWorld &World, int Id, const CNetObj_PlayerInput &Input)
{
	auto *pChar = World.GetCharacterById(Id);
	if(!pChar)
		return false;
	const vec2 Before = pChar->Core()->m_Pos;
	pChar->OnDirectInput(&Input);
	++World.m_GameTick;
	pChar->OnPredictedInput(&Input);
	World.Tick(); // all nearby tees retain their observed input, velocity and hooks
	pChar = World.GetCharacterById(Id);
	if(!pChar)
		return false;
	const vec2 Pos = pChar->Core()->m_Pos;
	auto *pCol = World.Collision();
	if(Pos.x < 0 || Pos.y < 0 || Pos.x >= pCol->GetWidth() * 32.f || Pos.y >= pCol->GetHeight() * 32.f)
		return false;
	const int Index = pCol->GetPureMapIndex(Pos);
	if(pCol->IsTeleport(Index) || pCol->IsEvilTeleport(Index) || pCol->IsCheckTeleport(Index) || pCol->IsCheckEvilTeleport(Index))
		return false;
	const int Samples = std::clamp(int(distance(Before, Pos) / 8.f) + 1, 1, 64);
	for(int i = 0; i <= Samples; ++i)
	{
		const vec2 P = mix(Before, Pos, float(i) / Samples);
		for(vec2 Offset : {vec2(-9, -9), vec2(9, -9), vec2(-9, 9), vec2(9, 9)})
			if(pCol->GetCollisionAt(P.x + Offset.x, P.y + Offset.y) == TILE_DEATH ||
				pCol->GetFrontCollisionAt(P.x + Offset.x, P.y + Offset.y) == TILE_DEATH)
				return false;
	}
	return true;
}

// A held button cannot launch a new hook from RETRACTED. Release for one
// native tick, then the next plan can throw again instead of holding forever.
inline void ReleaseFinishedHook(CGameWorld &World, int Id, CNetObj_PlayerInput &Input)
{
	const auto *pLocal = World.GetCharacterById(Id);
	if(!pLocal) return;
	const int State = pLocal->Core()->m_HookState;
	if(State == HOOK_RETRACTED || (State >= HOOK_RETRACT_START && State <= HOOK_RETRACT_END))
		Input.m_Hook = 0;
	const int Grabbed = pLocal->Core()->HookedPlayer();
	if(Grabbed >= 0)
		if(const auto *pTarget = World.GetCharacterById(Grabbed))
			if(FreezePrediction::Frozen(*pTarget)) Input.m_Hook = 0;
}

// Accept an action only when a braking or jumping continuation reaches stable
// ground. This is a finite-horizon certificate, not a guarantee about opponents.
inline bool Recoverable(CGameWorld &Source, int Id, const CNetObj_PlayerInput &First, int FirstTicks = INTERVAL)
{
	if(!Source.Collision() || !Source.GetCharacterById(Id))
		return false;
	CGameWorld After;
	Copy(After, Source, Id);
	for(int i = 0; i < FirstTicks; ++i)
	{
		const vec2 Before = After.GetCharacterById(Id)->Core()->m_Pos;
		if(!Step(After, Id, First))
			return false;
		const auto *pChar = After.GetCharacterById(Id);
		if(FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(After, Id, Before, pChar->Core()->m_Pos, 0.f))
			return false;
	}
	for(int Policy = 0; Policy < 4; ++Policy)
	{
		const int Jump = Policy & 1;
		CGameWorld Check;
		Copy(Check, After, Id);
		auto Input = First;
		Input.m_Hook = 0;
		Input.m_Fire = (Input.m_Fire + (Input.m_Fire & 1)) & INPUT_STATE_MASK;
		int Stable = 0;
		for(int Tick = 0; Tick < HORIZON; ++Tick)
		{
			auto *pChar = Check.GetCharacterById(Id);
			Input.m_Direction = Policy < 2 ? 0 : pChar->Core()->m_Vel.x > .5f ? -1 : pChar->Core()->m_Vel.x < -.5f ? 1 : 0;
			Input.m_Jump = Jump && Tick == (First.m_Jump ? 1 : 0);
			const vec2 Before = pChar->Core()->m_Pos;
			if(!Step(Check, Id, Input))
				break;
			pChar = Check.GetCharacterById(Id);
			if(FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(Check, Id, Before, pChar->Core()->m_Pos, 0.f))
				break;
			Stable = pChar->IsGrounded() && std::abs(pChar->Core()->m_Vel.x) < 1.f ? Stable + 1 : 0;
			if(Stable >= 3)
				return true;
		}
	}
	return false;
}

inline bool Plan(CGameWorld &Source, int Id, int Target, const bool *pOwn, int Tick,
	int CompensationTicks, SState &State, CNetObj_PlayerInput &Input, const vec2 *pWaypoint = nullptr)
{
	auto *pStart = Source.GetCharacterById(Id);
	if(!pStart || !Source.Collision() || FreezePrediction::Frozen(*pStart))
		return false;
	const int Elapsed = Tick - State.m_Tick;
	if(State.m_HasPlan && Elapsed >= 0 && Elapsed < INTERVAL)
	{
		auto Next = State.m_Plan[Elapsed];
		Next.m_PlayerFlags = Input.m_PlayerFlags;
		ReleaseFinishedHook(Source, Id, Next);
		if(Recoverable(Source, Id, Next, 1))
		{
			Input = Next;
			return true;
		}
	}
	CGameWorld Root;
	Copy(Root, Source, Id);
	const vec2 Origin = pStart->Core()->m_Pos;
	for(int Other = 0; Other < MAX_CLIENTS; ++Other)
		if(auto *pOther = Root.GetCharacterById(Other))
			if(Other != Id && distance(pOther->Core()->m_Pos, Origin) > 1600.f &&
				Other != pStart->Core()->HookedPlayer() && pOther->Core()->HookedPlayer() != Id)
				pOther->Destroy();
	// Source is already predicted. The caller supplies only the part of latency
	// that its clock has not covered, avoiding double compensation.
	State.m_Compensation = std::clamp(CompensationTicks, 0, 20);
	for(int i = 0; i < State.m_Compensation; ++i)
		if(!Step(Root, Id, State.m_HasPlan ? State.m_Plan[0] : Input))
			return false;
	if(FreezePrediction::Frozen(*Root.GetCharacterById(Id)))
		return false;
	auto *pCol = Root.Collision();
	const auto *pEnemy = Root.GetCharacterById(Target);
	const vec2 EnemyOrigin = pEnemy ? pEnemy->Core()->m_Pos : Origin;
	MioCombat::SField Field; Field.Build(Root, Id, Origin, EnemyOrigin);
	const float Bearing = angle(EnemyOrigin - Origin);
	const float GoalX = pWaypoint ? pWaypoint->x : EnemyOrigin.x;
	const int Toward = GoalX < Origin.x ? -1 : 1;
	const int HazardDir = Field.HazardDir(EnemyOrigin, Toward);
	struct SCandidate
	{
		MioCombat::TPlan m_Intent{};
		std::array<CNetObj_PlayerInput, HORIZON> m_Plan{};
		float m_Score = -1e30f;
		bool m_Warm = false, m_Brake = false;
		int m_BrakeJump = 0;
	};
	std::vector<SCandidate> Candidates;
	const int64_t Started = time_get();
	const int64_t Budget = time_freq() * 6 / 1000;
	State.m_Evaluated = 0;
	auto Evaluate = [&](SCandidate Candidate) {
		CGameWorld Sim; Copy(Sim, Root, Id);
		float Score = 0;
		const float EnemyStart = Field.Near(EnemyOrigin);
		float EnemyPrevious = EnemyStart;
		int Fire = Input.m_Fire, PreviousDir = Input.m_Direction;
		for(int t = 0; t < HORIZON; ++t)
		{
			const int Group = t / MioCombat::STEP_TICKS;
			const auto &Intent = Candidate.m_Intent[Group];
			auto *pLocal = Sim.GetCharacterById(Id);
			auto *pVictim = Sim.GetCharacterById(Target);
			auto Action = Candidate.m_Warm ? Candidate.m_Plan[t] : Input;
			Action.m_PlayerFlags = Input.m_PlayerFlags;
			Action.m_WantedWeapon = WEAPON_HAMMER + 1;
			if(!Candidate.m_Warm)
			{
				Action.m_Direction = Intent.m_Dir; Action.m_Jump = Intent.m_Jump; Action.m_Hook = Intent.m_Hook;
				if(Candidate.m_Brake)
				{
					Action.m_Direction = pLocal->Core()->m_Vel.x > .5f ? -1 : pLocal->Core()->m_Vel.x < -.5f ? 1 : 0;
					Action.m_Jump = Candidate.m_BrakeJump && t == (Input.m_Jump ? 1 : 0);
					Action.m_Hook = 0;
				}
				if(!pVictim && pWaypoint)
				{
					const vec2 Aim = direction(angle(*pWaypoint - pLocal->Core()->m_Pos) + Intent.m_Aim) * 1000.f;
					Action.m_TargetX = round_to_int(Aim.x); Action.m_TargetY = round_to_int(Aim.y);
				}
				if(pVictim)
				{
					const vec2 Intercept = MioCombat::RopeIntercept(*pCol, pLocal->Core()->m_Pos, *pVictim,
						float(pLocal->Core()->m_Tuning.m_HookLength), float(pLocal->Core()->m_Tuning.m_HookFireSpeed));
					const vec2 Aim = direction(angle(Intercept - pLocal->Core()->m_Pos) + Intent.m_Aim) * 1000.f;
					Action.m_TargetX = round_to_int(Aim.x); Action.m_TargetY = round_to_int(Aim.y);
				}
			}
			if(!Action.m_TargetX && !Action.m_TargetY) Action.m_TargetY = -1;
			ReleaseFinishedHook(Sim, Id, Action);
			const auto &Core = *pLocal->Core();
			const int Hooked = Core.HookedPlayer();
			const vec2 Aim(Action.m_TargetX, Action.m_TargetY), Dir = normalize(Aim);
			vec2 End = Core.m_Pos + Dir * float(Core.m_Tuning.m_HookLength);
			const int Wall = pCol->IntersectLineTeleHook(Core.m_Pos, End, &End, nullptr);
			vec2 Hit;
			auto *pHit = Sim.IntersectCharacter(Core.m_Pos, End, 0.f, Hit, pLocal, Id);
			if((Hooked >= 0 && Hooked < MAX_CLIENTS && pOwn[Hooked]) || (pHit && pOwn[pHit->GetCid()])) Action.m_Hook = 0;
			if(Action.m_Hook && Core.m_HookState == HOOK_IDLE && !(Wall && Wall != TILE_NOHOOK && Wall != TILE_TELEINHOOK))
			{
				bool Reachable = false;
				if(pVictim)
				{
					const vec2 Meet = MioCombat::RopeIntercept(*pCol, Core.m_Pos, *pVictim,
						float(Core.m_Tuning.m_HookLength), float(Core.m_Tuning.m_HookFireSpeed));
					const vec2 Delta = End - Core.m_Pos;
					const float Along = dot(Meet - Core.m_Pos, Delta) / std::max(1.f, dot(Delta, Delta));
					Reachable = Along >= 0 && Along <= 1 && distance(Meet, Core.m_Pos + Delta * Along) < 34.f;
				}
				if(!Reachable) Action.m_Hook = 0;
			}
			bool CanHammer = pVictim && !FreezePrediction::Frozen(*pVictim) &&
				distance(Core.m_Pos, pVictim->Core()->m_Pos) <= 80.f &&
				MioCombat::HammerWouldHit(Core.m_Pos, pVictim->Core()->m_Pos, pVictim->Core()->m_Vel, Aim);
			for(int Other = 0; CanHammer && Other < MAX_CLIENTS; ++Other)
				if(Other != Id)
					if(const auto *pOther = Sim.GetCharacterById(Other))
						if((pOwn[Other] || FreezePrediction::Frozen(*pOther)) &&
							MioCombat::HammerWouldHit(Core.m_Pos, pOther->Core()->m_Pos, pOther->Core()->m_Vel, Aim)) CanHammer = false;
			const bool WantFire = !Candidate.m_Brake && (Candidate.m_Warm ? (Action.m_Fire & 1) != 0 : Intent.m_Fire != 0) && CanHammer;
			if(t % MioCombat::STEP_TICKS == 0 || (!WantFire && (Fire & 1))) Fire = MioCombat::FireCounter(Fire, WantFire);
			Action.m_Fire = Fire;
			if(t % MioCombat::STEP_TICKS == 0 && Action.m_Direction != PreviousDir) Score -= .4f;
			PreviousDir = Action.m_Direction;
			Candidate.m_Plan[t] = Action;
			if(!Step(Sim, Id, Action)) { ++State.m_Evaluated; return; }
			Score += MioCombat::ScoreTick(Sim, Id, Target, Field, EnemyStart, EnemyPrevious, pWaypoint) * (1.f - Group / 18.f);
		}
		const auto *pEnd = Sim.GetCharacterById(Id), *pTargetEnd = Sim.GetCharacterById(Target);
		constexpr float TailWeight = .5f * .5f * (1.f - 8.f / 18.f);
		if(pEnd && FreezePrediction::Frozen(*pEnd)) Score -= TailWeight * 1.5f * std::clamp(pEnd->m_FreezeTime, 1, 150);
		if(pTargetEnd && FreezePrediction::Frozen(*pTargetEnd)) Score += TailWeight * std::clamp(pTargetEnd->m_FreezeTime, 1, 150);
		if(pTargetEnd && !FreezePrediction::Frozen(*pTargetEnd) && !Candidate.m_Plan.back().m_Hook)
			Score += TailWeight * 150.f * MioCombat::LandingHazard(Sim, Target);
		if(pEnd && !FreezePrediction::Frozen(*pEnd) && !Candidate.m_Plan.back().m_Hook)
			Score -= TailWeight * 150.f * 1.5f * MioCombat::LandingHazard(Sim, Id);
		Candidate.m_Score = Score; ++State.m_Evaluated; Candidates.push_back(Candidate);
	};
	if(State.m_HasPlan && Elapsed >= 0 && Elapsed < HORIZON)
	{
		SCandidate Warm; Warm.m_Warm = true;
		for(int t = 0; t < HORIZON; ++t) Warm.m_Plan[t] = State.m_Plan[std::min(t + Elapsed, HORIZON - 1)];
		for(int g = 0; g < MioCombat::STEPS; ++g)
		{
			const auto &a = Warm.m_Plan[g * 3];
			Warm.m_Intent[g] = {a.m_Direction, a.m_Jump, a.m_Hook, a.m_Fire & 1, 0};
		}
		Evaluate(Warm);
	}
	for(int Jump : {0, 1}) { SCandidate Brake; Brake.m_Brake = true; Brake.m_BrakeJump = Jump; Evaluate(Brake); }
	const auto Seeds = MioCombat::SeedPlans(Toward, HazardDir, pStart->Core()->HookedPlayer() == Target,
		pEnemy && distance(Origin, EnemyOrigin) <= float(pStart->Core()->m_Tuning.m_HookLength) && Field.Near(EnemyOrigin) >= .4f, Bearing);
	for(size_t i = 0; i < Seeds.size(); ++i)
	{
		if(i >= 3 && time_get() - Started > Budget * 2 / 3) break;
		SCandidate Candidate; Candidate.m_Intent = Seeds[i];
		Evaluate(Candidate);
	}
	MioCombat::SDistribution Dist;
	MioCombat::SRng Rng{uint32_t(Tick) * 7919u + uint32_t(Id + 1) * 104729u};
	for(int Iter = 0; Iter < 2; ++Iter)
	{
		std::stable_sort(Candidates.begin(), Candidates.end(), [](const auto &a, const auto &b) { return a.m_Score > b.m_Score; });
		std::vector<MioCombat::TPlan> Elite;
		for(size_t i = 0; i < std::min(size_t(6), Candidates.size()); ++i) Elite.push_back(Candidates[i].m_Intent);
		Dist.Refit(Elite);
		for(int i = 0; i < 20 && time_get() - Started <= Budget; ++i) { SCandidate Candidate; Candidate.m_Intent = Dist.Sample(Rng); Evaluate(Candidate); }
	}
	std::stable_sort(Candidates.begin(), Candidates.end(), [](const auto &A, const auto &B) { return A.m_Score > B.m_Score; });
	State.m_HasPlan = false;
	State.m_Tick = Tick;
	for(const auto &Candidate : Candidates)
	{
		if(Candidate.m_Score <= -1e29f)
			break;
		auto First = Candidate.m_Plan[0];
		ReleaseFinishedHook(Source, Id, First);
		if(Recoverable(Source, Id, First, 1) && Recoverable(Source, Id, First))
		{
			State.m_Plan = Candidate.m_Plan;
			State.m_Plan[0] = First;
			State.m_HasPlan = true;
			Input = First;
			return true;
		}
	}
	return false; // existing native emergency guard handles the fallback
}
}
#endif
