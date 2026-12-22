#ifndef GAME_CLIENT_MIO_SOLO_FLY_H
#define GAME_CLIENT_MIO_SOLO_FLY_H

#include <game/client/prediction/freeze_utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <vector>

// Single-tee flight. The goal belongs to the free camera, never to mouse aim.
class CMioSoloFly
{
public:
	enum
	{
		OFF,
		JET,
		HOOK
	};
	void Reset()
	{
		m_Tick = -1;
		m_Id = -1;
		m_Mode = OFF;
		m_Debt = vec2(0, 0);
		m_Available = false;
	}
	bool Available() const { return m_Available; }
	bool Step(CGameWorld &World, int Id, int Tick, int Mode, vec2 Goal, CNetObj_PlayerInput &Input)
	{
		auto *pChar = World.GetCharacterById(Id);
		if(!pChar || !World.Collision() || (Mode != JET && Mode != HOOK))
		{
			Reset();
			return false;
		}
		if(Id != m_Id || Mode != m_Mode || Tick < m_Tick)
			Reset();
		if(Tick == m_Tick)
		{
			const int Flags = Input.m_PlayerFlags;
			Input = m_Output;
			Input.m_PlayerFlags = Flags;
			return true;
		}
		const int Fire = m_Tick >= 0 ? m_Output.m_Fire : Input.m_Fire;
		m_Tick = Tick;
		m_Id = Id;
		m_Mode = Mode;
		Input.m_Fire = Release(Fire);
		Input.m_Direction = Input.m_Jump = Input.m_Hook = 0;
		m_Available = !FreezePrediction::Frozen(*pChar);
		if(m_Available && Mode == JET)
		{
			const auto *pCore = pChar->Core();
			const auto &Gun = pCore->m_aWeapons[WEAPON_GUN];
			const float Thrust = float(pCore->m_Tuning.m_JetpackStrength) / 100.f / 6.11f;
			m_Available = pCore->m_Jetpack && Gun.m_Got && Gun.m_Ammo != 0 && Thrust > .001f;
			if(m_Available)
			{
				Input.m_WantedWeapon = WEAPON_GUN + 1;
				const vec2 Error = Goal - pCore->m_Pos;
				const vec2 Desired(std::clamp(Error.x * .08f, -8.f, 8.f), std::clamp(Error.y * .08f, -5.f, 5.f));
				vec2 Force = (Desired - pCore->m_Vel) * .20f - vec2(0, float(pCore->m_Tuning.m_Gravity));
				if(length(Force) > Thrust)
					Force = normalize(Force) * Thrust;
				// Pulse-density thrust balances gravity without a permanent upward drift.
				m_Debt += Force;
				if(length(m_Debt) >= Thrust * .5f)
				{
					const vec2 Push = normalize(m_Debt);
					Aim(Input, -Push);
					Input.m_Fire = (Fire & 1) ? Fire : (Fire + 1) & INPUT_STATE_MASK;
					m_Debt -= Push * Thrust;
				}
				else
					Aim(Input, vec2(0, 1));
			}
		}
		else if(m_Available)
			Hook(World, Id, Goal, Input);
		if(!m_Available)
			m_Debt = vec2(0, 0);
		m_Output = Input;
		return true;
	}

private:
	static int Release(int Fire) { return (Fire + (Fire & 1)) & INPUT_STATE_MASK; }
	static void Aim(CNetObj_PlayerInput &Input, vec2 Delta)
	{
		if(length(Delta) < .001f)
			Delta = vec2(0, -1);
		Delta = normalize(Delta) * 1000.f;
		Input.m_TargetX = int(Delta.x);
		Input.m_TargetY = int(Delta.y);
	}
	void Hook(CGameWorld &World, int Id, vec2 Goal, CNetObj_PlayerInput &Input)
	{
		const auto *pCore = World.GetCharacterById(Id)->Core();
		const vec2 Pos = pCore->m_Pos, Vel = pCore->m_Vel;
		struct SAnchor
		{
			vec2 m_Pos;
			float m_Cost;
		};
		std::vector<SAnchor> Anchors;
		const vec2 Desired(std::clamp((Goal.x - Pos.x) * .08f, -7.f, 7.f), std::clamp((Goal.y - Pos.y) * .08f, -5.f, 5.f));
		const vec2 Pull = (Desired - Vel) * .25f - vec2(0, float(pCore->m_Tuning.m_Gravity));
		for(int Ray = 0; Ray < 48; ++Ray)
		{
			const float Angle = 2.f * pi * Ray / 48.f;
			const vec2 Dir(std::cos(Angle), std::sin(Angle));
			vec2 Hit, Before;
			if(World.Collision()->IntersectLineTeleHook(Pos, Pos + Dir * float(pCore->m_Tuning.m_HookLength), &Hit, &Before) != TILE_SOLID)
				continue;
			if(distance(Hit, Pos) < 4.f)
				continue;
			Anchors.push_back({Hit, -dot(Dir, Pull) * 200.f + distance(Hit, Pos) * .1f});
		}
		std::stable_sort(Anchors.begin(), Anchors.end(), [](const auto &A, const auto &B) { return A.m_Cost < B.m_Cost; });
		if(Anchors.size() > 4)
			Anchors.resize(4);
		// Keep a useful tile attachment; release for one tick before rehooking.
		if(pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() < 0)
			Anchors.push_back({pCore->m_HookPos, 0});
		m_Available = !Anchors.empty();
		CNetObj_PlayerInput Best = Input;
		float BestCost = std::numeric_limits<float>::max();
		for(int Anchor = -1; Anchor < int(Anchors.size()); ++Anchor)
			for(int Direction = -1; Direction <= 1; ++Direction)
			{
				auto Candidate = Input;
				Candidate.m_Direction = Direction;
				bool Hold = false;
				if(Anchor >= 0)
				{
					Aim(Candidate, Anchors[Anchor].m_Pos - Pos);
					Hold = pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() < 0 && distance(Anchors[Anchor].m_Pos, pCore->m_HookPos) < 24.f;
					const bool Flying = pCore->m_HookState == HOOK_FLYING && dot(normalize(Anchors[Anchor].m_Pos - Pos), pCore->m_HookDir) > .96f;
					Candidate.m_Hook = Hold || Flying || pCore->m_HookState == HOOK_IDLE || pCore->m_HookState == HOOK_RETRACTED;
				}
				m_Probe.CopyWorldClean(&World);
				m_Probe.m_WorldConfig.m_PredictEvents = false;
				m_Probe.m_WorldConfig.m_PredictTiles = true;
				m_Probe.m_WorldConfig.m_PredictFreeze = true;
				m_Probe.m_PredictedEvents.clear();
				float Cost = 0;
				for(int Step = 0; Step < 12; ++Step)
				{
					auto *pChar = m_Probe.GetCharacterById(Id);
					if(!pChar)
					{
						Cost += 1e8f;
						break;
					}
					const vec2 Before = pChar->Core()->m_Pos;
					auto Future = Candidate;
					if(Anchor >= 0 && Step > 0)
						Future.m_Hook = 1;
					pChar->OnDirectInput(&Future);
					pChar->OnPredictedInput(&Future);
					++m_Probe.m_GameTick;
					m_Probe.Tick();
					pChar = m_Probe.GetCharacterById(Id);
					if(!pChar)
					{
						Cost += 1e8f;
						break;
					}
					if(FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(m_Probe, Id, Before, pChar->Core()->m_Pos))
						Cost += 1e6f;
					const vec2 Err = pChar->Core()->m_Pos - Goal;
					const vec2 VErr = pChar->Core()->m_Vel - Desired;
					Cost += dot(Err, Err) * .015f + dot(VErr, VErr) * 4.f;
				}
				if(Cost < BestCost)
				{
					BestCost = Cost;
					Best = Candidate;
				}
			}
		Input = Best;
	}
	CGameWorld m_Probe;
	int m_Tick = -1, m_Id = -1, m_Mode = OFF;
	bool m_Available = false;
	vec2 m_Debt = vec2(0, 0);
	CNetObj_PlayerInput m_Output{};
};
#endif
