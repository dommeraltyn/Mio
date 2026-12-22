#ifndef GAME_CLIENT_PREDICTION_EDGE_BLOCK_H
#define GAME_CLIENT_PREDICTION_EDGE_BLOCK_H

#include "freeze_utils.h"

// Margin is a spatial gap in map units (32 units per tile), independent of speed.
// Probe the native stopping path, rather than dropping movement and trusting friction.
inline int MioEdgeBlockDirection(CGameWorld &World, int ClientId, const CNetObj_PlayerInput &Input, float Margin)
{
	auto *pStart = World.GetCharacterById(ClientId);
	if(!pStart || !pStart->IsGrounded())
		return Input.m_Direction;
	const float Velocity = pStart->Core()->m_Vel.x;
	const int Brake = Velocity > .1f ? -1 : Velocity < -.1f ? 1 :
								  0;
	const auto SafeStop = [&](int FirstDirection, int ReactionTicks) {
		CGameWorld Check;
		Check.CopyWorldClean(&World);
		Check.m_LocalClientId = ClientId;
		Check.m_WorldConfig.m_PredictEvents = false;
		Check.m_WorldConfig.m_PredictFreeze = true;
		Check.m_WorldConfig.m_PredictTiles = true;
		Check.m_PredictedEvents.clear();
		CNetObj_PlayerInput Probe = Input;
		Probe.m_Fire = (Probe.m_Fire + (Probe.m_Fire & 1)) & INPUT_STATE_MASK;
		auto *pChar = Check.GetCharacterById(ClientId);
		for(int Step = 0; Step < 64; ++Step)
		{
			const vec2 Before = pChar->Core()->m_Pos;
			const float Speed = pChar->Core()->m_Vel.x;
			const int Travel = Speed > .1f ? 1 : Speed < -.1f ? -1 :
									    FirstDirection;
			Probe.m_Direction = Step < ReactionTicks ? FirstDirection : Speed > .1f ? -1 :
									    Speed < -.1f        ? 1 :
												  0;
			pChar->OnDirectInput(&Probe);
			++Check.m_GameTick;
			pChar->OnPredictedInput(&Probe);
			Check.Tick();
			pChar = Check.GetCharacterById(ClientId);
			if(!pChar || !pChar->IsGrounded() || FreezePrediction::Frozen(*pChar) ||
				FreezePrediction::Touches(Check, ClientId, Before, pChar->Core()->m_Pos))
				return false;
			// Use the native tee footprint and stopper restrictions at the requested gap.
			const vec2 Ahead = pChar->Core()->m_Pos + vec2(Travel * Margin, 0.f);
			const float Half = pChar->GetProximityRadius() / 2.f;
			auto *pCollision = Check.Collision();
			if(!pCollision->CheckPoint(Ahead + vec2(Travel * Half, Half + 5.f)) &&
				!(pCollision->GetMoveRestrictions(Ahead + vec2(0.f, Half + 4.f), 0.f) & CANTMOVE_DOWN))
				return false;
			const float NewSpeed = pChar->Core()->m_Vel.x;
			if(Step >= ReactionTicks && (std::abs(NewSpeed) <= .1f || Speed * NewSpeed <= 0.f))
				return true;
		}
		return false;
	};
	// Two ticks reserve room for the next input update; higher speed also needs more braking distance.
	if(SafeStop(Input.m_Direction, 2))
		return Input.m_Direction;
	if(SafeStop(0, 1))
		return 0;
	return Brake;
}

#endif
