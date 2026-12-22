#include "mio_movement_guard.h"
#include <base/math.h>
#include <base/mem.h>
#include <base/time.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/client/projectile_data.h>
#include <game/collision.h>
#include <algorithm>
#include <array>
#include <limits>
#include <vector>

namespace MioMovement
{
namespace
{
constexpr int MAX_HORIZON = 32, MAX_THREATS = 64;
struct SThreat
{
	std::array<vec2, MAX_HORIZON + 1> m_Pos{};
	int m_Ticks = 0;
	bool m_Explosive = false, m_Impact = false, m_Hook = false;
};
std::vector<SThreat> Threats(CGameWorld &World, int Id, int Horizon, bool Own, bool Hooks)
{
	std::vector<SThreat> Out;
	auto *pLocal = World.GetCharacterById(Id);
	if(World.m_WorldConfig.m_IsSolo) return Out;
	for(auto *pEntity = World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pEntity && int(Out.size()) < MAX_THREATS; pEntity = pEntity->TypeNext())
	{
		auto *pProjectile = static_cast<CProjectile *>(pEntity);
		const auto Data = pProjectile->GetData();
		if((Data.m_Owner == Id && !Own) || (Data.m_Owner >= 0 && Data.m_Owner != Id && !pLocal->CanCollide(Data.m_Owner))) continue;
		if(Data.m_Type != WEAPON_GRENADE && Data.m_Type != WEAPON_GUN && Data.m_Type != WEAPON_SHOTGUN) continue;
		SThreat Threat;
		Threat.m_Explosive = Data.m_Explosive;
		const float Now = float(World.GameTick() - Data.m_StartTick) / World.GameTickSpeed();
		if(Now < 0) continue;
		Threat.m_Pos[0] = pProjectile->GetPos(Now);
		// A cheap distance bound avoids copying worlds when projectiles are irrelevant.
		if(distance(Threat.m_Pos[0], pLocal->Core()->m_Pos) > 1800.f) continue;
		const int Life = pProjectile->GetLifeSpan();
		const int Ticks = Life >= 0 ? std::min(Horizon, Life + 1) : Horizon;
		for(int t = 1; t <= Ticks; ++t)
		{
			const vec2 Next = pProjectile->GetPos(Now + float(t) / World.GameTickSpeed());
			vec2 Hit;
			const bool Impact = World.Collision()->IntersectLine(Threat.m_Pos[t-1], Next, &Hit, nullptr) != 0;
			Threat.m_Pos[t] = Impact ? Hit : Next;
			Threat.m_Ticks = t;
			if(Impact) { Threat.m_Impact = true; break; }
		}
		Out.push_back(Threat);
	}
    if(Hooks) for(int Other=0;Other<MAX_CLIENTS && int(Out.size())<MAX_THREATS;++Other)
    {
        auto *pOther=World.GetCharacterById(Other);
        if(Other==Id || !pOther || !pLocal->CanCollide(Other) || !pOther->Core()->m_Tuning.m_PlayerHooking || pOther->Core()->m_HookHitDisabled) continue;
        const auto *Core=pOther->Core();
        if(Core->m_HookState!=HOOK_FLYING) continue;
        SThreat Threat; Threat.m_Hook=true; Threat.m_Pos[0]=Core->m_HookPos;
        if(distance(Threat.m_Pos[0],pLocal->Core()->m_Pos)>1000.f) continue;
        const vec2 Dir=Core->m_HookDir;
        if(length(Dir)<.01f) continue;
        for(int t=1;t<=Horizon;++t)
        {
            const vec2 Next=Threat.m_Pos[t-1]+Dir*float(Core->m_Tuning.m_HookFireSpeed);
            vec2 Hit;
            const bool Impact=World.Collision()->IntersectLineTeleHook(Threat.m_Pos[t-1],Next,&Hit,nullptr)!=0;
            Threat.m_Pos[t]=Impact?Hit:Next; Threat.m_Ticks=t;
            if(Impact || distance(Core->m_Pos,Threat.m_Pos[t])>=float(Core->m_Tuning.m_HookLength)) break;
        }
        Out.push_back(Threat);
    }
	return Out;
}
struct SPath
{
	bool m_Safe = true;
	int m_Danger = 0;
	float m_Risk = 0;
	vec2 m_End{}, m_Vel{};
};
SPath Simulate(CGameWorld &Source, int Id, const CNetObj_PlayerInput &Raw, const CNetObj_PlayerInput &Action, int Delay, int Horizon, float Margin, const std::vector<SThreat> &Threats, int64_t Deadline, bool StopAtZero)
{
	CGameWorld Sim;
	Sim.CopyWorldClean(&Source);
	Sim.m_LocalClientId = Id;
	Sim.m_WorldConfig.m_PredictTiles = Sim.m_WorldConfig.m_PredictFreeze = true;
	Sim.m_WorldConfig.m_PredictEvents = false;
	Sim.m_PredictedEvents.clear();
	SPath Result;
	for(int t = 1; t <= Horizon; ++t)
	{
		if(time_get_impl() > Deadline) { Result.m_Safe = false; return Result; }
		auto *pChar = Sim.GetCharacterById(Id);
		if(!pChar) { Result.m_Safe = false; Result.m_Danger = t; return Result; }
		const vec2 Before = pChar->Core()->m_Pos;
		auto In = t <= Delay ? Raw : Action;
		if(StopAtZero && t > Delay && Action.m_Direction && pChar->Core()->m_Vel.x * Action.m_Direction >= 0.f)
			In.m_Direction = 0;
		// Future manual shots are unknown; do not invent repeated attacks during a movement probe.
		In.m_Fire = (In.m_Fire + (In.m_Fire & 1)) & INPUT_STATE_MASK;
		pChar->OnDirectInput(&In); ++Sim.m_GameTick;
		pChar->OnPredictedInput(&In); Sim.Tick();
		pChar = Sim.GetCharacterById(Id);
		if(!pChar) { Result.m_Safe = false; Result.m_Danger = t; return Result; }
		Result.m_End = pChar->Core()->m_Pos; Result.m_Vel = pChar->Core()->m_Vel;
		const bool Teleported = distance(Before, Result.m_End) > 256.f;
		if(FreezePrediction::Frozen(*pChar) || FreezePrediction::At(Sim, Id, Result.m_End) ||
			(!Teleported && FreezePrediction::Touches(Sim, Id, Before, Result.m_End, Margin)) ||
			Sim.Collision()->GetCollisionAt(Result.m_End.x, Result.m_End.y) == TILE_DEATH ||
			Sim.Collision()->GetFrontCollisionAt(Result.m_End.x, Result.m_End.y) == TILE_DEATH)
		{ Result.m_Safe = false; Result.m_Danger = t; return Result; }
		for(const auto &Threat : Threats)
		{
			if(t > Threat.m_Ticks || Teleported) continue;
			// Relative swept motion catches fast projectiles crossing between two ticks.
			vec2 Closest;
			const vec2 A = Threat.m_Pos[t-1] - Before, B = Threat.m_Pos[t] - Result.m_End;
			if(!closest_point_on_line(A, B, vec2(0,0), Closest)) Closest = A;
			const float Gap = length(Closest);
			const float Radius = (Threat.m_Hook?30.f:20.f) + Margin;
			if(Gap < Radius) Result.m_Risk += (Threat.m_Hook?5.f:1.f) * (1.f + (Radius - Gap) / Radius);
			if(Threat.m_Explosive && Threat.m_Impact && t == Threat.m_Ticks)
			{
				const float Blast = distance(Threat.m_Pos[t], Result.m_End);
				if(Blast < 135.f + Margin) Result.m_Risk += 2.f * (1.f - Blast / (135.f + Margin));
			}
		}
	}
	return Result;
}
}
void CGuard::Reset() { m_LastTick = m_LastId = m_WorldTick = -1; m_EdgeDirection = 0; }
SResult CGuard::Apply(CGameWorld &World, int Id, int Tick, CNetObj_PlayerInput &Input, const SOptions &O)
{
	SResult Result;
	if(!O.m_FreezeEdge) m_EdgeDirection = 0;
	auto *pChar = World.GetCharacterById(Id);
	if((!O.m_FreezeEdge && !O.m_Dodge) || !pChar || !World.Collision() || FreezePrediction::Frozen(*pChar)) { Reset(); return Result; }
	if(m_LastTick == Tick && m_LastId == Id && m_WorldTick == World.GameTick() && O == m_Options && !mem_comp(&Input, &m_Input, sizeof(Input)))
	{ Input = m_Output; return m_Result; }
	m_LastTick = Tick; m_LastId = Id; m_WorldTick = World.GameTick(); m_Options = O; m_Input = Input;
	const int EdgeH = std::clamp(O.m_EdgeHorizon, 4, MAX_HORIZON), DodgeH = std::clamp(O.m_DodgeHorizon, 4, MAX_HORIZON);
	const int64_t Deadline = time_get_impl() + time_freq() * (O.m_Dodge?6:3) / 1000;
	const auto Probe = [&](const auto &Raw, const auto &Action, int Delay, int Horizon, const auto &Threats, bool StopAtZero = false) {
		if(time_get_impl() > Deadline) { SPath Incomplete; Incomplete.m_Safe = false; return Incomplete; }
		++Result.m_Simulations; return Simulate(World, Id, Raw, Action, Delay, Horizon, std::clamp(O.m_Margin,0,12), Threats, Deadline, StopAtZero);
	};
	const std::vector<SThreat> Empty;
	if(O.m_Dodge)
	{
		const auto Shots = Threats(World, Id, DodgeH, O.m_DodgeOwn, O.m_DodgeHooks);
		Result.m_Threats = int(Shots.size());
		if(!Shots.empty() || O.m_DodgeFreeze)
		{
			const auto Raw = Input;
			const auto Baseline = Probe(Raw, Raw, 0, DodgeH, Shots);
			if(Baseline.m_Risk > 0 || (O.m_DodgeFreeze && !Baseline.m_Safe && Baseline.m_Danger>0))
			{
				float Best = Baseline.m_Safe ? Baseline.m_Risk : std::numeric_limits<float>::max();
				int BestChanges = 3;
				for(int Dir : {Raw.m_Direction, 0, -1, 1}) for(int Jump : {int(!!Raw.m_Jump), int(!Raw.m_Jump)})
				{
					if(!O.m_Jump && Jump != !!Raw.m_Jump) continue;
					auto Action = Raw; Action.m_Direction = Dir; Action.m_Jump = Jump;
					if(!mem_comp(&Action, &Raw, sizeof(Raw))) continue;
					const auto Path = Probe(Raw, Action, 0, DodgeH, Shots);
					const int Changes = (Dir != Raw.m_Direction) + (Jump != !!Raw.m_Jump);
					if(Path.m_Safe && (!Baseline.m_Safe || Path.m_Risk < Baseline.m_Risk) && (Path.m_Risk < Best || (Path.m_Risk == Best && Changes < BestChanges)))
					{ Best = Path.m_Risk; BestChanges = Changes; Input = Action; }
				}
				Result.m_DodgeChanged = mem_comp(&Input, &Raw, sizeof(Raw)) != 0;
			}
		}
	}
	if(O.m_FreezeEdge)
	{
		const auto Raw = Input;
		if(Raw.m_Direction && Raw.m_Direction != m_EdgeDirection) m_EdgeDirection = 0;
		const auto Baseline = Probe(Raw, Raw, 0, EdgeH, Empty);
		if(Baseline.m_Safe) m_EdgeDirection = 0;
		else if(Baseline.m_Danger)
		{
			auto Brake = Raw;
			const int Motion = pChar->Core()->m_Vel.x > .1f ? 1 : pChar->Core()->m_Vel.x < -.1f ? -1 : 0;
			Brake.m_Direction = m_EdgeDirection && Motion != m_EdgeDirection ? 0 : -Motion;
			const auto Safe = Probe(Raw, Brake, 0, EdgeH, Empty, true);
			if(Safe.m_Safe)
			{
				// Four ticks of lead cover input delivery; the latch prevents re-acceleration at the edge.
				const auto Later = Probe(Raw, Brake, 4, EdgeH, Empty, true);
				if(m_EdgeDirection || (!Later.m_Safe && Later.m_Danger))
				{
					if(!m_EdgeDirection) m_EdgeDirection = Raw.m_Direction ? Raw.m_Direction : Motion;
					Input.m_Direction = Brake.m_Direction;
					Result.m_EdgeChanged = Input.m_Direction != Raw.m_Direction;
				}
			}
		}
	}
	m_Output = Input; m_Result = Result; return Result;
}
}
