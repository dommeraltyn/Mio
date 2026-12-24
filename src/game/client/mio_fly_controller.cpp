#include "mio_fly_controller.h"

#include <base/time.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entity.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace
{
	struct SStyle
	{
		int m_Technique;
		float m_Gap;
		float m_FireBias;
	};
	// The three PSEUDO variants cover the flight regimes (physics-checked with
	// DDNet-PyEngine): gap 40 lifts the fastest, gap 48 / bias +1 settles best
	// on long horizontal travel, gap 56 / bias +1 holds the calmest hover. The
	// old 48/-1 variant hammered too eagerly to settle anywhere.
	constexpr SStyle STYLES[] = {
		// A normal vertical hammer adds about -11 velocity. Fire around half
		// that downward speed to balance the two halves of a hover cycle.
		{CMioFlyController::PSEUDO, 48, 5.5f},
		{CMioFlyController::PSEUDO, 40, 4.5f},
		{CMioFlyController::PSEUDO, 56, 6.f},
		{CMioFlyController::PSEUDO, 40, 0},
		{CMioFlyController::PSEUDO, 48, 1},
		{CMioFlyController::PSEUDO, 56, 1},
		{CMioFlyController::HAMMER, 52, 0},
		{CMioFlyController::HAMMER, 64, 1},
		{CMioFlyController::KINTA, 48, 0},
		{CMioFlyController::SPEED, 48, -1},
		{CMioFlyController::HOOK, 100, 0},
		{CMioFlyController::HAMMERHIT, 60, 0},
		{CMioFlyController::DEEP, 48, 0},
		{CMioFlyController::ROCKET, 56, 0},
		{CMioFlyController::SHOTGUN, 56, 0},

		{CMioFlyController::JETPACK, 56, 0},
	};
	float Square(float V) { return V * V; }
	int ReleaseFire(int Fire) { return (Fire + (Fire & 1)) & INPUT_STATE_MASK; }
	void Fire(CNetObj_PlayerInput &Input, bool Press)
	{
		Input.m_Fire = Press ? ((Input.m_Fire + 2) | 1) & INPUT_STATE_MASK : ReleaseFire(Input.m_Fire);
	}
	void Aim(CNetObj_PlayerInput &Input, vec2 Delta)
	{
		if(length(Delta) < 0.001f)
			Delta = vec2(0, -1);
		Delta = normalize(Delta);
		Input.m_TargetX = int(Delta.x * 1000);
		Input.m_TargetY = int(Delta.y * 1000);
	}
	int Steer(float Error, float Velocity, float MaxSpeed, float Accel)
	{
		MaxSpeed = std::max(0.f, MaxSpeed);
		Accel = std::max(.1f, std::abs(Accel));
		// Brake as soon as the target is inside the stopping distance
		// v²/(2a) and hold that until the tee has slowed down. The old
		// pure proportional rule re-decided the direction every tick and
		// sawed A/D around the goal (jitter at arrival, twitchy hover).
		const float Stop = Square(Velocity) / (2.f * Accel);
		if(Velocity > 0.45f && Error <= Stop)
			return -1;
		if(Velocity < -0.45f && Error >= -Stop)
			return 1;
		const float Desired = std::clamp(Error * 0.13f, -MaxSpeed, MaxSpeed);
		const float Delta = Desired - Velocity;
		return Delta > Accel * 0.35f ? 1 : Delta < -Accel * 0.35f ? -1 :
									    0;
	}
	// Direct velocity controller for symmetric riding: steer so the tee's
	// horizontal speed converges to a desired value instead of chasing a
	// position. Used by the pseudo-fly dummy to mirror the pilot 1:1.
	int SteerVelocity(float VelErr, float MaxSpeed, float Accel)
	{
		MaxSpeed = std::max(0.f, MaxSpeed);
		Accel = std::max(.1f, std::abs(Accel));
		const float Desired = std::clamp(VelErr, -MaxSpeed, MaxSpeed);
		return Desired > Accel * 0.35f ? 1 : Desired < -Accel * 0.35f ? -1 :
										0;
	}
	bool Frozen(const CCharacter *pChar)
	{
		return FreezePrediction::Frozen(*pChar);
	}
	bool CanUse(const CCharacter *pChar, int Weapon)
	{
		const auto &W = pChar->Core()->m_aWeapons[Weapon];
		return W.m_Got && W.m_Ammo != 0;
	}
	bool Available(int Technique, CCharacter *pMain, CCharacter *pDummy)
	{
		switch(Technique)
		{
		case CMioFlyController::HOOK: return pMain->Core()->m_Tuning.m_PlayerHooking && pDummy->Core()->m_Tuning.m_PlayerHooking && !pMain->Core()->m_HookHitDisabled && !pDummy->Core()->m_HookHitDisabled;
		case CMioFlyController::DEEP: return (pMain->Core()->m_DeepFrozen || pDummy->Core()->m_DeepFrozen) && CanUse(pMain, WEAPON_HAMMER) && CanUse(pDummy, WEAPON_HAMMER) && !pMain->HammerHitDisabled() && !pDummy->HammerHitDisabled();
		case CMioFlyController::ROCKET: return CanUse(pMain, WEAPON_GRENADE);
		case CMioFlyController::SHOTGUN: return (CanUse(pDummy, WEAPON_SHOTGUN) && !pDummy->ShotgunHitDisabled()) || (CanUse(pMain, WEAPON_SHOTGUN) && !pMain->ShotgunHitDisabled());
		case CMioFlyController::JETPACK: return CanUse(pMain, WEAPON_GUN) && pMain->Core()->m_Jetpack;
		default: return CanUse(pDummy, WEAPON_HAMMER) && !pDummy->HammerHitDisabled();
		}
	}
	bool RescueWillWork(CGameWorld &Source, int TargetId, int RescuerId, CNetObj_PlayerInput Target, CNetObj_PlayerInput Rescuer)
	{
		CGameWorld Probe;
		Probe.CopyWorldClean(&Source);
		Probe.m_WorldConfig.m_PredictEvents = false;
		Probe.m_WorldConfig.m_PredictWeapons = true;
		Probe.m_PredictedEvents.clear();
		Fire(Rescuer, true);
		for(int Tick = 0; Tick < 2; ++Tick)
		{
			auto *pTarget = Probe.GetCharacterById(TargetId), *pRescuer = Probe.GetCharacterById(RescuerId);
			if(!pTarget || !pRescuer)
				return false;
			if(RescuerId < TargetId)
				pRescuer->OnDirectInput(&Rescuer);
			pTarget->OnDirectInput(&Target);
			if(RescuerId >= TargetId)
				pRescuer->OnDirectInput(&Rescuer);
			++Probe.m_GameTick;
			pTarget->OnPredictedInput(&Target);
			pRescuer->OnPredictedInput(&Rescuer);
			Probe.Tick();
			pTarget = Probe.GetCharacterById(TargetId);
			pRescuer = Probe.GetCharacterById(RescuerId);
			if(!pTarget || !pRescuer || pTarget->m_FreezeTime || Frozen(pRescuer) || FreezePrediction::At(Probe, TargetId, pTarget->Core()->m_Pos))
				return false;
		}
		return true;
	}
	// Generate inputs from the simulated state on every tick, rather than assuming
	// constant velocities. Core collision/order, hammer hitboxes and cooldowns run in CGameWorld.
	void Inputs(CGameWorld &World, const CMioFlyController::SRequest &R, SStyle Style, int Horizontal, int Tick, vec2 &TripleAim, bool &HaveTripleAim,
		CNetObj_PlayerInput &Main, CNetObj_PlayerInput &Dummy, CMioFlyController::SFlightState &Flight)
	{
		CCharacter *pM = World.GetCharacterById(R.m_MainId), *pD = World.GetCharacterById(R.m_DummyId);
		const int MainFireBefore = Main.m_Fire, DummyFireBefore = Dummy.m_Fire;
		auto *pMC = pM->Core(), *pDC = pD->Core();
		const vec2 MP = pMC->m_Pos, DP = pDC->m_Pos, MV = pMC->m_Vel, DV = pDC->m_Vel;
		const vec2 Delta = DP - MP;

		const float Dist = length(Delta), Closing = Dist > .01f ? -dot(DV - MV, Delta / Dist) : 0;
		const auto &MT = pMC->m_Tuning, &DT = pDC->m_Tuning;
		const float MA = pM->IsGrounded() ? float(MT.m_GroundControlAccel) : float(MT.m_AirControlAccel);
		const float DA = pD->IsGrounded() ? float(DT.m_GroundControlAccel) : float(DT.m_AirControlAccel);
		const float MS = pM->IsGrounded() ? float(MT.m_GroundControlSpeed) : float(MT.m_AirControlSpeed);
		const float DS = pD->IsGrounded() ? float(DT.m_GroundControlSpeed) : float(DT.m_AirControlSpeed);
		const float PilotSpeed = R.m_ChainCount > 1 ? std::min(MS, 2.f) : R.m_Triple ? std::min(MS, 5.f) :
											       MS;
		Main.m_Direction = R.m_Copy ? R.m_Main.m_Direction : Steer(R.m_Goal.x + float(Horizontal * 12) - MP.x, MV.x, PilotSpeed, MA);
		if(Style.m_Technique == CMioFlyController::PSEUDO)
		{
			// Pseudo fly rides as one symmetric column: the dummy matches the
			// pilot's horizontal velocity and only trims the offset error. The
			// old position lead (MP.x + MV.x * 2) made the dummy accelerate
			// ahead of the pilot, so every hammer hit pushed the pair sideways
			// and the flight serpented instead of holding a straight line.
			const float DesiredVX = MV.x + std::clamp((MP.x - DP.x) * 0.12f, -6.f, 6.f);
			Dummy.m_Direction = SteerVelocity(DesiredVX - DV.x, DS, DA);
		}
		else
			Dummy.m_Direction = Steer(MP.x + MV.x * 2 - DP.x, DV.x, DS, DA);
		if(R.m_Copy || Style.m_Technique == CMioFlyController::KINTA)
			Dummy.m_Direction = Main.m_Direction;
		Main.m_WantedWeapon = Dummy.m_WantedWeapon = WEAPON_HAMMER + 1;
		Main.m_NextWeapon = Main.m_PrevWeapon = Dummy.m_NextWeapon = Dummy.m_PrevWeapon = 0;
		Main.m_PlayerFlags &= ~PLAYERFLAG_CHATTING;
		Dummy.m_PlayerFlags &= ~PLAYERFLAG_CHATTING;
		Aim(Main, Delta);
		Aim(Dummy, -Delta);
		Main.m_Jump = !Frozen(pM) && pM->IsGrounded() && R.m_Goal.y < MP.y - 12 ? 1 : 0;
		Dummy.m_Jump = !Frozen(pD) && pD->IsGrounded() && (MP.y < DP.y - 20 || MV.y < -1) && Dist < 120 ? 1 : 0;
		const bool Rehook = pMC->m_HookState == HOOK_RETRACTED || (pMC->m_HookState == HOOK_GRABBED && pMC->HookedPlayer() != R.m_DummyId);
		bool Hook = true;
		if(pMC->HookedPlayer() == R.m_DummyId)
		{
			// Release anticipation: once free, the dummy decelerates only
			// by gravity (~0.5 px/tick²), so its run-out grows with the
			// SQUARE of the closing speed (v²/2g) — the old linear rule
			// released far too late and let the dummy slam into the main.
			// Holding through the post-hammer divergence is deliberate:
			// the taut hook is a spring (hook drag scales with distance)
			// that drags the dummy along AND damps the bounce; releasing
			// on every divergence removed that damping and was the main
			// source of the ±120px porpoising around the goal.
			const float Coast = Square(std::max(0.f, Closing)) / (2.f*std::max(.1f,float(DT.m_Gravity)));
			Hook = Dist - Coast > Style.m_Gap;
			if(pD->GetReloadTimer() > 0 && Closing > 0 && Dist - Closing * (pD->GetReloadTimer() + 2) < 44)
				Hook = false;
		}
		// Triples need the same release/braking window as pairs. The lower
		// tee keeps its third-player hook independently while facing the pilot.
		// Longer managed chains retain their separate tether policy.
		Main.m_Hook = (Hook || R.m_ChainCount > 1) && !Rehook;
		Dummy.m_Hook = 0;
		const float EY = R.m_Goal.y - MP.y;
		// Mio fly v15: descend faster toward a crosshair below and brake
		// later - the pair should drop onto the goal instead of hovering
		// above it with brake-hammer bounces.
		const float DesiredVY = std::clamp(EY * 0.10f, -8.f, 9.f);
		const bool NeedLift = MV.y > DesiredVY + Style.m_FireBias * float(DT.m_HammerStrength);
		const bool InHammerRange = Dist <= 62.f && std::abs(Delta.x) < 36.f;
		bool DHammer = !pD->HammerHitDisabled() && pD->GetReloadTimer() == 0 && InHammerRange && NeedLift;
		// Preserve a body-clear gap even when the requested height is already met.
		const bool ContactSoon = Delta.y > 20 && Closing > .5f && Dist - Closing * 3.f < 39.f;
		if(ContactSoon && InHammerRange && !Frozen(pD) && !pD->HammerHitDisabled() && pD->GetReloadTimer() == 0)
			DHammer = true;
		bool MHammer = false;
		if(Style.m_Technique == CMioFlyController::PSEUDO)
			// Keep contact through the hammer window. Height/velocity bias
			// decides whether a hit is needed; an early hit can overshoot.
			DHammer = DHammer && (Closing > 0.5f || Dist < 44.f || pM->IsGrounded() || pD->IsGrounded() || Frozen(pM));
		if(Style.m_Technique == CMioFlyController::SPEED)
		{
			if(EY < -140 && Dist < 64 && pD->GetReloadTimer() <= 1 && !(pMC->m_Jumped & 2))
				Main.m_Jump = !(pMC->m_Jumped & 1);
			DHammer = DHammer && (MV.y > -14.f) && Dist < 58.f;
		}
		if(Style.m_Technique == CMioFlyController::HAMMER)
			Main.m_Hook = !Rehook && Dist > 38;
		if(Style.m_Technique == CMioFlyController::HOOK || Style.m_Technique == CMioFlyController::HAMMERHIT)
		{
			const bool DummyUpper = DP.y < MP.y - 26 || (pDC->HookedPlayer() == R.m_MainId && DP.y < MP.y + 12);
			if(DummyUpper)
			{
				Dummy.m_Hook = pDC->m_HookState != HOOK_RETRACTED && !(pDC->m_HookState == HOOK_GRABBED && pDC->HookedPlayer() != R.m_MainId);
				Main.m_Hook = 0;
			}
			else
				Main.m_Hook = !Rehook;
			const float Side = R.m_Goal.x > MP.x + 12 ? 1.f : R.m_Goal.x < MP.x - 12 ? -1.f :
												   (Delta.x >= 0 ? -1.f : 1.f);
			// Avoid body collisions in hookfly without a hookthrough wall.
			if(std::abs(Delta.x) < 36 && Dist < 110)
			{
				Main.m_Direction = DummyUpper ? int(-Side) : int(Side);
				Dummy.m_Direction = -Main.m_Direction;
			}
			if(!Frozen(pM) && MV.y > 1 && EY < -40 && !(pMC->m_Jumped & 2) && !DummyUpper)
				Main.m_Jump = !(pMC->m_Jumped & 1);
			if(!Frozen(pD) && DV.y > 1 && EY < -40 && !(pDC->m_Jumped & 2) && DummyUpper)
				Dummy.m_Jump = !(pDC->m_Jumped & 1);
			DHammer = Style.m_Technique == CMioFlyController::HAMMERHIT && InHammerRange && !DummyUpper && pD->GetReloadTimer() == 0;
			MHammer = Style.m_Technique == CMioFlyController::HAMMERHIT && InHammerRange && DummyUpper && pM->GetReloadTimer() == 0;
		}
		if(Style.m_Technique == CMioFlyController::DEEP || R.m_Aled)
		{
			// Held fire executes during the legitimate one-tick unfreeze window.
			if(Frozen(pM) && InHammerRange)
				DHammer = pD->GetReloadTimer() == 0;
			if(Frozen(pD) && InHammerRange)
				MHammer = pM->GetReloadTimer() == 0 && (NeedLift || !pDC->m_DeepFrozen);
			if(pDC->m_DeepFrozen && InHammerRange)
				DHammer = pD->GetReloadTimer() == 0 && NeedLift;
		}
		if(Style.m_Technique == CMioFlyController::ROCKET)
		{
			Main.m_WantedWeapon = WEAPON_GRENADE + 1;
			Aim(Main, vec2(std::clamp(-MV.x * 0.1f, -.6f, .6f), 1));
			MHammer = NeedLift && pM->GetReloadTimer() == 0;
		}
		if(Style.m_Technique == CMioFlyController::SHOTGUN)
		{
			MHammer = DHammer = false;
			if(CanUse(pD, WEAPON_SHOTGUN) && !pD->ShotgunHitDisabled())
			{
				Dummy.m_WantedWeapon = WEAPON_SHOTGUN + 1;
				DHammer = DP.y < MP.y - 20 && pD->GetReloadTimer() == 0;
				Dummy.m_Jump = !Frozen(pD) && (pD->IsGrounded() || (DV.y > 1 && !(pDC->m_Jumped & 2))) ? !(pDC->m_Jumped & 1) : 0;
			}
			if(CanUse(pM, WEAPON_SHOTGUN) && !pM->ShotgunHitDisabled())
			{
				Main.m_WantedWeapon = WEAPON_SHOTGUN + 1;
				MHammer = MP.y < DP.y - 20 && pM->GetReloadTimer() == 0;
			}
		}
		if(Style.m_Technique == CMioFlyController::JETPACK)
		{
			Main.m_WantedWeapon = WEAPON_GUN + 1;
			Aim(Main, -(R.m_Goal - MP) + MV * 12.f);
			MHammer = NeedLift;
		}
		Fire(Main, MHammer);
		Fire(Dummy, DHammer);
		if(R.m_ChainCount <= 1 && Style.m_Technique < CMioFlyController::ROCKET)
		{
			const float Gap = DP.y - MP.y;
			// Resume a split formation too, e.g. when enabled with one tee
			// already on each side. Find only ordinary one-tile freeze.
			if(R.m_Aled && !Flight.m_AledStage && !Frozen(pM) && !Frozen(pD) && std::abs(MP.x - DP.x) >= 32 && Dist < 85)
			{
				const int Side = MP.x > DP.x ? 1 : -1;
				for(float X = DP.x; Side * (MP.x - X) > 0; X += Side * 2)
				{
					const vec2 Point(X, MP.y);
					if(!FreezePrediction::At(World, R.m_MainId, Point)) continue;
					const int Index = World.Collision()->GetPureMapIndex(Point);
					const int Tile = World.Collision()->GetTileIndex(Index), Front = World.Collision()->GetFrontTileIndex(Index);
					if(Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Front == TILE_DFREEZE || Front == TILE_LFREEZE) break;
					int Width = 0;
					// Mio v13: same widened strip limit as the column crossing.
					while(Width <= 64 && FreezePrediction::At(World, R.m_MainId, Point + vec2(Side * Width, 0))) Width += 2;
					if(Width > 62 || Side * (MP.x - X) <= Width) break;
					Flight.m_SettingUp = false;
					Flight.m_AledStage = 4;
					Flight.m_AledTicks = 0;
					Flight.m_Side = Side;
					Flight.m_Near = X - Side * 2;
					Flight.m_Far = X + Side * (Width + 2);
					Flight.m_Anchor = DP;
					break;
				}
			}
			if(Flight.m_SettingUp && Gap >= 36 && std::abs(Delta.x) < 30)
				Flight.m_SettingUp = false;
			if(!Flight.m_AledStage && pM->IsGrounded() && pD->IsGrounded() && Gap < 20)
				Flight.m_SettingUp = true;
			if(Flight.m_SettingUp && !Frozen(pM))
			{
				// One climber, one quiet base. Do not make both tees jump/hook
				// or hammer one another while establishing the formation.
				const float Side = MP.x < DP.x - 4 ? -1.f : MP.x > DP.x + 4 ? 1.f :
								    R.m_Goal.x >= DP.x      ? 1.f :
											      -1.f;
				const float TargetX = Gap < 42 ? DP.x + Side * 40.f : DP.x;
				Main.m_Direction = Steer(TargetX - MP.x, MV.x, std::min(MS, 5.f), MA);
				Main.m_Jump = pM->IsGrounded() ? std::abs(Delta.x) >= 28 : (MV.y > -.5f && Gap < 42 && !(pMC->m_Jumped & 2) && !(pMC->m_Jumped & 1));
				Main.m_Hook = 0;
				Dummy.m_Direction = Dummy.m_Jump = Dummy.m_Hook = 0;
				Main.m_Fire = ReleaseFire(MainFireBefore);
				Dummy.m_Fire = ReleaseFire(DummyFireBefore);
				return;
			}
			if(Frozen(pM))
				Flight.m_SettingUp = false;
			if(R.m_Aled && !Flight.m_SettingUp)
			{
				// Aled is a native-physics rollout with a stationary, unfrozen base.
				// Only ordinary, single-tile freeze strips are deliberate crossings.
				// Mio v13: arm the crossing whenever the pair is actually travelling
				// toward the strip (the goal must lie at/beyond its near edge) and
				// scan further ahead so the base settles BEFORE the tee arrives.
				if(!Flight.m_AledStage && !Frozen(pM) && !Frozen(pD) && std::abs(R.m_Goal.x - MP.x) > 12)
				{
					const int Side = R.m_Goal.x > MP.x ? 1 : -1;
					for(int Offset = 4; Offset <= 160; Offset += 4)
					{
						const vec2 Point = MP + vec2(Side * Offset, 0);
						if(!FreezePrediction::At(World, R.m_MainId, Point))
							continue;
						const int Index = World.Collision()->GetPureMapIndex(Point);
						const int Tile = World.Collision()->GetTileIndex(Index), Front = World.Collision()->GetFrontTileIndex(Index);
						if(Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Front == TILE_DFREEZE || Front == TILE_LFREEZE)
							break;
						int Width = 0;
						// Mio v13: strips up to 4 tiles are crossed as well; every push
						// stays verified by RescueWillWork, wider strips just repeat
						// the freeze-cycle rescue instead of giving up.
						while(Width <= 64 && FreezePrediction::At(World, R.m_MainId, Point + vec2(Side * Width, 0)))
							Width += 2;
						if(Width > 62 || FreezePrediction::At(World, R.m_DummyId, DP))
							break;
						// cross only when the goal is at/beyond the strip near edge
						if(Side * (R.m_Goal.x - (Point.x - Side * 2)) < -8)
							break;
						Flight.m_AledStage = 1;
						Flight.m_AledTicks = 0;
						Flight.m_Side = Side;
						Flight.m_Near = Point.x - Side * 2;
						Flight.m_Far = Point.x + Side * (Width + 2);
						Flight.m_Anchor = vec2(Flight.m_Near - Side * 2, DP.y);
						break;
					}
				}
				if(Flight.m_AledStage)
				{
					++Flight.m_AledTicks;
					const int Side = Flight.m_Side;
					const bool UpperClear = !FreezePrediction::At(World, R.m_MainId, MP);
					const bool LowerClear = !FreezePrediction::At(World, R.m_DummyId, DP);
					Main.m_Fire = ReleaseFire(MainFireBefore);
					Dummy.m_Fire = ReleaseFire(DummyFireBefore);
					Main.m_Jump = Dummy.m_Jump = Dummy.m_Hook = 0;
					Main.m_Hook = !Rehook && Dist - Square(std::max(0.f, Closing)) > 44.f;
					Dummy.m_Direction = Steer(Flight.m_Anchor.x - DP.x, DV.x, std::min(DS, 3.f), DA);
					if(Flight.m_AledStage == 1)
					{
						const bool BaseReady = std::abs(DP.x - Flight.m_Anchor.x) < 4 && std::abs(DV.x) < 1.5f && Gap >= 42 && Gap <= 54 && !Frozen(pD) && pD->GetReloadTimer() == 0;
						Main.m_Direction = BaseReady ? Side : Steer(Flight.m_Near - MP.x, MV.x, 3.f, MA);
						if(BaseReady || Frozen(pM))
							Flight.m_AledStage = 2;
						else if((Dist <= 62.f) && NeedLift && LowerClear && !Frozen(pD))
							Fire(Dummy, true);
					}
					if(Flight.m_AledStage == 2)
					{
						// Mio v13: keep the rescuer still while the upper tee is in
						// hammer reach (do not spend the reload early); when it froze
						// deeper in the strip, the rescuer walks to the strip edge
						// instead of waiting for the whole freeze to expire.
						Dummy.m_Direction = (Dist <= 62.f || Frozen(pD)) ? (std::abs(DV.x) > .5f ? (DV.x > 0 ? -1 : 1) : 0) : Steer(Flight.m_Near - DP.x, DV.x, std::min(DS, 3.f), DA);
						Main.m_Direction = Side;
						if(pM->m_FreezeTime > 0 && UpperClear && LowerClear && (Dist <= 64.f) && !Frozen(pD) && pD->GetReloadTimer() == 0 && RescueWillWork(World, R.m_MainId, R.m_DummyId, Main, Dummy))
							Fire(Dummy, true);
						if(!Frozen(pM) && UpperClear && Side * (MP.x - Flight.m_Far) >= 0)
							Flight.m_AledStage = Side * (R.m_Goal.x - Flight.m_Far) > 64 ? 3 : 4;
					}
					if(Flight.m_AledStage == 4)
					{
						const int StripIndex = World.Collision()->GetPureMapIndex(vec2((Flight.m_Near + Flight.m_Far) * .5f, MP.y));
						const float Centre = World.Collision()->GetPos(StripIndex).x - .5f;
						Flight.m_Near = Centre - Side * 17;
						Flight.m_Far = Centre + Side * 17;
						// Independent A/D on either side: no column alignment and
						// no forced lower crossing while the goal is at the strip.
						Main.m_Direction = Steer(Flight.m_Far + Side * 6 - MP.x, MV.x, 4.f, MA);
						Dummy.m_Direction = Steer(Flight.m_Near - Side * 6 - DP.x, DV.x, 3.f, DA);
						const float VerticalClosing = std::max(0.f, MV.y - DV.y);
						Main.m_Hook = !Rehook && Dist - Square(std::max(0.f, Closing)) > Style.m_Gap;
						if(Gap < 12 && MV.y > -1 && !(pMC->m_Jumped & 2) && !(pMC->m_Jumped & 1))
							Main.m_Jump = 1;
						// Hook drag is diagonal here. Counter its inward acceleration
						// before it can pull the base into the freeze centre tile.
						if(Side * (DP.x + DV.x * 3 - Flight.m_Near) > -4)
							Dummy.m_Direction = -Side;
						if(Side * (MP.x + MV.x * 3 - Flight.m_Far) < 4)
							Main.m_Direction = Side;
						const bool SplitNeedLift = MV.y > DesiredVY + std::clamp(Style.m_FireBias - 3.f, 0.f, 3.f) || (Gap < 32 && VerticalClosing > .5f);
						if(LowerClear && UpperClear && !Frozen(pD) && Dist <= 64 && pD->GetReloadTimer() == 0 && (SplitNeedLift || Frozen(pM)) && RescueWillWork(World, R.m_MainId, R.m_DummyId, Main, Dummy))
							Fire(Dummy, true);
						if(Side * (R.m_Goal.x - Flight.m_Far) > 64)
							Flight.m_AledStage = 3;
						const float Middle = (Flight.m_Near + Flight.m_Far) * .5f;
						if(!Frozen(pM) && !Frozen(pD) &&
							!FreezePrediction::At(World, R.m_MainId, vec2(Middle, MP.y)) &&
							!FreezePrediction::At(World, R.m_DummyId, vec2(Middle, DP.y)))
							Flight.m_AledStage = 0;
					}
					if(Flight.m_AledStage == 3)
					{
						// The recovered tee takes over: bring the base across, remain
						// within hammer reach, then restore normal pair flight.
						Main.m_Hook = !Rehook && Dist - Square(std::max(0.f, Closing)) > 44.f;
						Main.m_Direction = Steer(Flight.m_Far + Side * 15 - MP.x, MV.x, 3.f, MA);
						Dummy.m_Direction = Side;
						if(pD->m_FreezeTime > 0 && LowerClear && UpperClear && Dist <= 64.f && !Frozen(pM) && pM->GetReloadTimer() == 0)
						{
							auto RescueInput = Main;
							RescueInput.m_Jump = !(pMC->m_Jumped & 2) && !(pMC->m_Jumped & 1);
							if(RescueWillWork(World, R.m_DummyId, R.m_MainId, Dummy, RescueInput))
							{
								Main = RescueInput;
								Fire(Main, true);
							}
						}
						if(!Frozen(pD) && !Frozen(pM) && LowerClear && UpperClear && Side * (DP.x - Flight.m_Far) >= 0)
						{
							Flight.m_AledStage = 0;
							Flight.m_AledTicks = 0;
						}
					}
					if(Flight.m_AledStage == 4)
						Flight.m_AledTicks = 0;
					else if(Flight.m_AledTicks > 260)
					{
						// Mio v13: ride out a whole freeze cycle (180 ticks) plus the
						// rescue swing; and ALWAYS zero the counter together with the
						// stage - the same field doubles as the role-swap counter in
						// Step(), a large leftover forced an instant mid-flight swap
						// right after a timed-out crossing (aled worked only once).
						Flight.m_AledStage = 0;
						Flight.m_AledTicks = 0;
					}
				}
			}
		}
		// An attached hook does not need to face its target. Keep the third
		// tee tethered while the dummy faces/strikes the pilot with its hammer.
		const int ThirdId = pDC->HookedPlayer();
		if(R.m_Triple && pDC->m_HookState == HOOK_GRABBED && ThirdId >= 0 && ThirdId != R.m_MainId && World.GetCharacterById(ThirdId))
			Dummy.m_Hook = 1;
		else if(R.m_Triple && !(Dummy.m_Fire & 1) && !Flight.m_AledStage && !Dummy.m_Hook && Dist < 150 && !Frozen(pM) && !Frozen(pD))
		{
			// The third tee drifts slowly relative to the pair, so a
			// fresh MAX_CLIENTS ray-cast scan every 3 ticks is plenty;
			// scanning each tick multiplied the search cost for nothing.
			if(Tick % 3 == 0)
			{
				HaveTripleAim = false;
				CCharacter *pTarget = nullptr;
				float Best = 230;
				for(int Id = 0; Id < MAX_CLIENTS; ++Id)
				{
					auto *pC = World.GetCharacterById(Id);
					if(!pC || Id == R.m_MainId || Id == R.m_DummyId || !pD->CanCollide(Id))
						continue;
					vec2 V = pC->Core()->m_Pos - DP;
					if(V.y < 50 || length(V) >= Best)
						continue;
					vec2 Hit, Before;
					if(World.Collision()->IntersectLineTeleHook(DP, pC->Core()->m_Pos, &Hit, &Before))
						continue;
					// Do not pass the pilot on the way to a third tee.
					const float T = std::clamp(dot(MP - DP, V) / std::max(1.f, dot(V, V)), 0.f, 1.f);
					if(distance(MP, DP + V * T) < 34)
						continue;
					pTarget = pC;
					Best = length(V);
				}
				if(pTarget && pDC->m_HookState != HOOK_RETRACTED)
				{
					TripleAim = pTarget->Core()->m_Pos - DP;
					HaveTripleAim = true;
				}
			}
			if(HaveTripleAim)
			{
				Aim(Dummy, TripleAim);
				Dummy.m_Hook = 1;
			}
		}
	}
	void GuardPairGap(CGameWorld &Source, CGameWorld &Probe, const CMioFlyController::SRequest &R, CMioFlyController::SResult &Out, const CMioFlyController::SFlightState &InitialFlight)
	{
		auto *pUpper = Source.GetCharacterById(R.m_MainId), *pLower = Source.GetCharacterById(R.m_DummyId);
		if(!pUpper || !pLower || R.m_ChainCount > 1 || Out.m_SettingUp || Out.m_Technique >= CMioFlyController::ROCKET || pUpper->Core()->m_CollisionDisabled)
			return;
		const bool Anchored = Out.m_AledStage == 1 || Out.m_AledStage == 2;
		if(Out.m_AledStage == 2 || Out.m_AledStage == 4 || (Anchored && (Frozen(pUpper) || Frozen(pLower) || FreezePrediction::At(Source, R.m_MainId, pUpper->Core()->m_Pos))))
			return;
		const vec2 Delta = pLower->Core()->m_Pos - pUpper->Core()->m_Pos;
		const float Dist = length(Delta);
		const float Closing = Dist > .01f ? -dot(pLower->Core()->m_Vel - pUpper->Core()->m_Vel, Delta) / Dist : 0;
		if(Dist > 180 || Closing <= 0 || Dist - Closing * 10.f > 42.f)
			return;
		const int64_t Started = time_get_impl();
		float BestGap = -1;
		CNetObj_PlayerInput BestUpper = Out.m_Main, BestLower = Out.m_Dummy;
		for(int Action = 0; Action < 5; ++Action)
		{
			if(Action > 1 && time_get_impl() - Started > time_freq() / 2000)
				break;
			auto Upper = Out.m_Main, Lower = Out.m_Dummy;
			if(Action > 0)
				Upper.m_Hook = 0;
			if(Action == 2)
			{
				Aim(Lower, -Delta);
				Lower.m_WantedWeapon = WEAPON_HAMMER + 1;
				Fire(Lower, true);
			}
			if(Action == 3 || Action == 4)
			{
				const int Side = Action == 3 ? -1 : 1;
				Upper.m_Direction = Side;
				Lower.m_Direction = Anchored ? 0 : -Side;
			}
			Probe.CopyWorldClean(&Source);
			Probe.m_WorldConfig.m_PredictEvents = false;
			Probe.m_WorldConfig.m_PredictWeapons = true;
			Probe.m_PredictedEvents.clear();
			const auto FirstUpper = Upper, FirstLower = Lower;
			auto Flight = InitialFlight;
			Flight.m_SettingUp = false;
			vec2 TripleAim(0, 0);
			bool HaveTripleAim = false;
			float Gap = 1000;
			for(int Tick = 0; Tick < 8; ++Tick)
			{
				auto *pU = Probe.GetCharacterById(R.m_MainId), *pL = Probe.GetCharacterById(R.m_DummyId);
				if(!pU || !pL)
				{
					Gap = -1e6f;
					break;
				}
				if(Tick)
					Inputs(Probe, R, STYLES[Out.m_StyleIndex], 0, Tick, TripleAim, HaveTripleAim, Upper, Lower, Flight);
				if(Tick < 4 && Action >= 3)
				{
					Upper.m_Direction = Action == 3 ? -1 : 1;
					Lower.m_Direction = Anchored ? 0 : -Upper.m_Direction;
				}
				if(R.m_DummyId < R.m_MainId)
					pL->OnDirectInput(&Lower);
				pU->OnDirectInput(&Upper);
				if(R.m_DummyId >= R.m_MainId)
					pL->OnDirectInput(&Lower);
				++Probe.m_GameTick;
				pU->OnPredictedInput(&Upper);
				pL->OnPredictedInput(&Lower);
				Probe.Tick();
				pU = Probe.GetCharacterById(R.m_MainId);
				pL = Probe.GetCharacterById(R.m_DummyId);
				if(!pU || !pL || pU->Core()->m_DeepFrozen || pL->Core()->m_DeepFrozen || pU->Core()->m_LiveFrozen || pL->Core()->m_LiveFrozen || (Frozen(pU) && Frozen(pL)) || (!Flight.m_AledStage && ((!Frozen(pUpper) && Frozen(pU)) || (!Frozen(pLower) && Frozen(pL)))))
				{
					Gap = -1e6f;
					break;
				}
				Gap = std::min(Gap, distance(pU->Core()->m_Pos, pL->Core()->m_Pos));
			}
			if(Action == 0 && Gap >= 38)
				return;
			if(Gap > BestGap)
			{
				BestGap = Gap;
				BestUpper = FirstUpper;
				BestLower = FirstLower;
			}
		}
		Out.m_Main = BestUpper;
		Out.m_Dummy = BestLower;
	}

}

const char *CMioFlyController::Name(int Technique)
{
	static const char *const NAMES[] = {"Auto", "Hammerfly", "Pseudofly", "Kinta", "Speedfly", "Hookfly", "Hammerhitfly", "Deepfly", "Rocketfly", "Shotgunfly", "Jetpack"};
	return NAMES[std::clamp(Technique, 0, int(std::size(NAMES)) - 1)];
}
void CMioFlyController::Reset()
{
	m_Simulation.Clear();
	m_Tick = m_MainId = m_DummyId = m_Requested = -1;
	m_Result = {};
	m_SearchResult = {};
	m_Flight = {};
	m_RoleMain = m_RoleDummy = m_UpperId = -1;
}
bool CMioFlyController::Step(CGameWorld &World, const SRequest &Request, SResult &Result)
{
	auto *pMain = World.GetCharacterById(Request.m_MainId), *pDummy = World.GetCharacterById(Request.m_DummyId);
	if(!pMain || !pDummy || !World.Collision())
	{
		Reset();
		return false;
	}
	const bool Flexible = !Request.m_Triple && Request.m_ChainCount <= 1 && Request.m_Technique < ROCKET;
	if(m_RoleMain != Request.m_MainId || m_RoleDummy != Request.m_DummyId || World.m_GameTick < m_Tick || m_UpperId < 0)
	{
		Reset();
		m_RoleMain = Request.m_MainId;
		m_RoleDummy = Request.m_DummyId;
		m_UpperId = Request.m_MainId;
		if(Flexible)
		{
			const auto Ease = [&](CCharacter *pUpper, CCharacter *pLower) {
				const vec2 U = pUpper->Core()->m_Pos, L = pLower->Core()->m_Pos;
				float Cost = (U.y - L.y) * 8.f + std::abs(U.x - Request.m_Goal.x) * .05f + pUpper->Core()->m_Vel.y * 4.f;
				if(Frozen(pLower) || pLower->HammerHitDisabled() || !CanUse(pLower, WEAPON_HAMMER))
					Cost += 100000;
				if(Frozen(pUpper))
					Cost += 1000;
				for(int Y = 16; Y <= 80; Y += 16)
					if(World.Collision()->CheckPoint(U + vec2(0, -Y)))
						Cost += 1000;
				return Cost;
			};
			if(Ease(pDummy, pMain) < Ease(pMain, pDummy))
				m_UpperId = Request.m_DummyId;
		}
	}
	if(Flexible && World.m_GameTick != m_Tick && !m_Flight.m_AledStage && !m_Flight.m_SettingUp)
	{
		const auto *pUpper = World.GetCharacterById(m_UpperId);
		const int LowerId = m_UpperId == Request.m_MainId ? Request.m_DummyId : Request.m_MainId;
		const auto *pLower = World.GetCharacterById(LowerId);
		if(pUpper && pLower && !Frozen(pUpper) && !Frozen(pLower) && pUpper->Core()->m_Pos.y > pLower->Core()->m_Pos.y + 36)
		{
			if(++m_Flight.m_AledTicks >= 3)
			{
				m_UpperId = LowerId;
				m_Flight = {};
				m_Flight.m_SettingUp = false;
				m_Tick = -1;
				m_SearchResult = {};
			}
		}
		else
			m_Flight.m_AledTicks = 0;
	}
	SRequest Oriented = Request;
	const bool Swap = Flexible && m_UpperId == Request.m_DummyId;
	if(Swap)
	{
		std::swap(Oriented.m_MainId, Oriented.m_DummyId);
		std::swap(Oriented.m_Main, Oriented.m_Dummy);
		// Keep the user's main tee at the camera goal even if it is the lower tee.
		Oriented.m_Goal.y -= std::clamp(pMain->Core()->m_Pos.y - pDummy->Core()->m_Pos.y, 36.f, 120.f);
		if(Request.m_Copy)
			Oriented.m_Main.m_Direction = Request.m_Main.m_Direction;
	}
	if(!Solve(World, Oriented, Result))
		return false;
	if(Swap)
		std::swap(Result.m_Main, Result.m_Dummy);
	m_Result = Result;
	return true;
}

bool CMioFlyController::Solve(CGameWorld &World, const SRequest &R, SResult &Result)
{
	auto *pMain = World.GetCharacterById(R.m_MainId), *pDummy = World.GetCharacterById(R.m_DummyId);
	if(!pMain || !pDummy || !World.Collision() || !std::isfinite(R.m_Goal.x) || !std::isfinite(R.m_Goal.y))
	{
		Reset();
		return false;
	}
	if(World.m_GameTick == m_Tick && m_MainId == R.m_MainId && m_DummyId == R.m_DummyId && m_Requested == R.m_Technique && m_Copy == R.m_Copy && m_Triple == R.m_Triple && m_Aled == R.m_Aled && m_ChainCount == R.m_ChainCount && m_aChain == R.m_aChain && (!R.m_Copy || m_CopyDirection == R.m_Main.m_Direction))
	{
		// One solve per game tick, no goal-distance re-check: the main and
		// dummy input paths hit the same cache, so a moving camera can no
		// longer trigger a second full search within the same tick.
		Result = m_SearchResult;
		return true;
	}
	const int64_t Start = time_get_impl();
	const bool MainFrozen = Frozen(pMain), DummyFrozen = Frozen(pDummy);
	const float StartDistance = distance(pMain->Core()->m_Pos, pDummy->Core()->m_Pos);
	float Best = std::numeric_limits<float>::infinity();
	SResult Out;
	SFlightState BestFlight = m_Flight;
	bool RequestedAvailable = R.m_Technique == AUTO || Available(R.m_Technique, pMain, pDummy);
	int Actors = 0;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		Actors += World.GetCharacterById(Id) != nullptr;
    // Remote spectators/tees must not shorten a complete pair hammer cycle.
    // Keep nearby actors, current hook partners and projectile owners in the model.
    CGameWorld Planning;
    CGameWorld *pSearch=&World;
    if(Actors>4)
    {
        Planning.CopyWorldClean(&World);
        std::array<bool,MAX_CLIENTS> Keep{};
        Keep[R.m_MainId]=Keep[R.m_DummyId]=true;
        for(int i=0;i<R.m_ChainCount;++i) if(R.m_aChain[i]>=0 && R.m_aChain[i]<MAX_CLIENTS) Keep[R.m_aChain[i]]=true;
        for(auto *E=World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE);E;E=E->TypeNext())
        { const int Id=static_cast<CProjectile *>(E)->GetOwner(); if(Id>=0 && Id<MAX_CLIENTS) Keep[Id]=true; }
        for(auto *E=World.FindFirst(CGameWorld::ENTTYPE_LASER);E;E=E->TypeNext())
        { const int Id=static_cast<CLaser *>(E)->GetOwner(); if(Id>=0 && Id<MAX_CLIENTS) Keep[Id]=true; }
        const vec2 MainPos=pMain->Core()->m_Pos,DummyPos=pDummy->Core()->m_Pos;
        const float PairSpeed=std::max(length(pMain->Core()->m_Vel),length(pDummy->Core()->m_Vel));
        Actors=0;
        for(int Id=0;Id<MAX_CLIENTS;++Id) if(auto *pC=Planning.GetCharacterById(Id))
        {
            const auto *Core=pC->Core();
            const int Hooked=Core->HookedPlayer();
            const bool Linked=Hooked==R.m_MainId || Hooked==R.m_DummyId || pMain->Core()->HookedPlayer()==Id || pDummy->Core()->HookedPlayer()==Id;
            const float Reach=800.f+40.f*(length(Core->m_Vel)+PairSpeed);
            const bool Far=distance(Core->m_Pos,MainPos)>Reach && distance(Core->m_Pos,DummyPos)>Reach;
            if(!Keep[Id] && !Linked && Far) pC->Destroy();
            else ++Actors;
        }
        pSearch=&Planning;
    }
    const int MinHorizon=R.m_Triple || R.m_ChainCount>1?10:24;
    const int Horizon=std::clamp(((R.m_Triple || R.m_ChainCount>1)?180:72)/std::max(1,Actors),MinHorizon,R.m_ChainCount>1 || R.m_Aled?40:28);
	struct SCandidate
	{
		SStyle m_Style;
		int m_Action;
		int m_StyleIndex;
	};
	std::array<SCandidate, 32> Candidates{};
	std::array<int, std::size(STYLES)> Eligible{};
	int CandidateCount = 0, EligibleCount = 0;
	for(int i = 0; i < int(std::size(STYLES)); ++i)
	{
		const auto &Style = STYLES[i];
		// The heavier chain keeps its established lift cadence. Balanced
		// two-tee hover impulses do not lift a packed tail reliably.
		if(R.m_ChainCount > 1 && Style.m_Technique == PSEUDO && Style.m_FireBias >= 4.f)
			continue;
		if(R.m_ChainCount <= 1 && Style.m_Technique == PSEUDO && Style.m_FireBias < 4.f && R.m_Goal.y > pMain->Core()->m_Pos.y - 180.f)
			continue; // Aggressive climbing impulses must not become the hover cadence.

		if(!Available(Style.m_Technique, pMain, pDummy) ||
			(RequestedAvailable && R.m_Technique != AUTO && R.m_Technique != Style.m_Technique))
			continue;
		if(R.m_Technique == AUTO &&
			((Style.m_Technique == SPEED && R.m_Goal.y > pMain->Core()->m_Pos.y - 140) ||
				(Style.m_Technique == HOOK && Available(HAMMER, pMain, pDummy) && StartDistance < 130) ||
				(Style.m_Technique == HAMMERHIT && pDummy->Core()->m_Pos.y > pMain->Core()->m_Pos.y) ||
				(Style.m_Technique == DEEP && !pDummy->Core()->m_DeepFrozen && !pMain->Core()->m_DeepFrozen) ||
				(Style.m_Technique == ROCKET && R.m_Goal.y > pMain->Core()->m_Pos.y + 60)))
			continue;
		Eligible[EligibleCount++] = i;
	}
	if(!EligibleCount)
	{
		Reset();
		return false;
	}
	int Incumbent = Eligible[0];
	if(m_MainId == R.m_MainId && m_DummyId == R.m_DummyId && m_SearchResult.m_Candidates)
		for(int i = 0; i < EligibleCount; ++i)
			if(Eligible[i] == m_SearchResult.m_StyleIndex)
				Incumbent = Eligible[i];
	auto Add = [&](int Style, int Action) {
		for(int i = 0; i < CandidateCount; ++i)
			if(Candidates[i].m_StyleIndex == Style && Candidates[i].m_Action == Action)
				return;
		Candidates[CandidateCount++] = {STYLES[Style], Action, Style};
	};
	Add(Incumbent, 0);
	if(StartDistance < 80)
		Add(Incumbent, 4);
	if(R.m_ChainCount > 1 || R.m_Triple || R.m_Aled)
		Add(Incumbent, 5); // A passive tail needs the pilot pair to brake before a swing reaches freeze.
	if(m_SearchResult.m_Action)
		Add(Incumbent, m_SearchResult.m_Action);
	// Hook timing must be searched even when the budget cannot fit every style.
	Add(Incumbent, 1);
	Add(Incumbent, 2);
	const int Rotation = std::max(0, World.m_GameTick / 3) % EligibleCount;
	for(int i = 0; i < EligibleCount; ++i)
		Add(Eligible[(i + Rotation) % EligibleCount], 0);
	Add(Incumbent, 3);
	Add(Incumbent, 4);
	// Leave frame time for rendering and the real prediction world. Native
	// trajectories are shared by both connections, once per predicted tick.
	const bool VerticalTransition = Actors <= 4 && std::abs(R.m_Goal.y - pMain->Core()->m_Pos.y) > 100.f;
	const int64_t Budget = time_freq() * ((R.m_ChainCount > 1 || R.m_Triple) ? 10 : VerticalTransition ? 7 :
													     5) /
			       4000;
	int64_t PreviousCost = 0;
	for(int Index = 0; Index < CandidateCount; ++Index)
	{
		const int64_t CandidateStart = time_get_impl();
		const int64_t Elapsed = CandidateStart - Start;
		// Always finish at least one native trajectory. Estimate the next one
		// from actual measured costs so a dense server cannot multiply a frame
		// stall by all 25 candidates. One trajectory can exceed this soft budget.
		if(Index > 0 && Elapsed + std::max(PreviousCost, Elapsed / Index) > Budget)
			break;
		const auto Style = Candidates[Index].m_Style;
		const int Action = Candidates[Index].m_Action;
		m_Simulation.CopyWorldClean(pSearch);
		m_Simulation.m_LocalClientId = R.m_MainId;
		m_Simulation.m_WorldConfig.m_PredictEvents = false;
		m_Simulation.m_WorldConfig.m_PredictWeapons = true;
		m_Simulation.m_PredictedEvents.clear();
		auto Main = *pMain->LatestInput(), Dummy = *pDummy->LatestInput();
		Main.m_PlayerFlags = R.m_Main.m_PlayerFlags;
		Dummy.m_PlayerFlags = R.m_Dummy.m_PlayerFlags;
		CNetObj_PlayerInput FirstMain{}, FirstDummy{};
		std::array<CNetObj_PlayerInput, MAX_CLIENTS> ChainInputs{}, FirstChain{};
		for(int i = 1; i < R.m_ChainCount; ++i)
			if(auto *pC = m_Simulation.GetCharacterById(R.m_aChain[i]))
				ChainInputs[R.m_aChain[i]] = *pC->LatestInput();
		std::array<int, MAX_CLIENTS> ControlledIds{};
		int ControlledCount = 2;
		ControlledIds[0] = R.m_MainId;
		ControlledIds[1] = R.m_DummyId;
		for(int i = 1; i < R.m_ChainCount; ++i)
			ControlledIds[ControlledCount++] = R.m_aChain[i];
		std::sort(ControlledIds.begin(), ControlledIds.begin() + ControlledCount);
		float Cost = 0;
		vec2 TripleAim(0, 0);
		bool HaveTripleAim = false;
		auto Flight = m_Flight;
		SFlightState FirstFlight;
		const bool WeaponStyle = Style.m_Technique >= ROCKET;
		if(WeaponStyle)
			Cost += 1500; // Prefer renewable pair techniques when equally effective.
		// Hysteresis: the incumbent technique must be beaten by a clear
		// margin before we switch. Flip-flopping styles mid-flight read as
		// jitter and burn the dummy's hammer reload on every transition.
		if(R.m_Technique == AUTO && m_Tick >= 0 && World.m_GameTick - m_Tick <= 4 && m_MainId == R.m_MainId && m_DummyId == R.m_DummyId && m_SearchResult.m_Technique != Style.m_Technique)
			Cost += 2500;
		for(int Tick = 0; Tick < Horizon; ++Tick)
		{
			auto *pM = m_Simulation.GetCharacterById(R.m_MainId), *pD = m_Simulation.GetCharacterById(R.m_DummyId);
			if(!pM || !pD)
			{
				Cost += 1e9f;
				break;
			}
			Inputs(m_Simulation, R, Style, 0, Tick, TripleAim, HaveTripleAim, Main, Dummy, Flight);
			if(Action == 5 && Flight.m_AledStage != 4 && (Tick < 10 || (R.m_Aled && !Flight.m_AledStage)))
			{
				const float MainVX = pM->Core()->m_Vel.x, DummyVX = pD->Core()->m_Vel.x;
				Main.m_Direction = MainVX > .25f ? -1 : MainVX < -.25f ? 1 :
											 0;
				Dummy.m_Direction = DummyVX > .25f ? -1 : DummyVX < -.25f ? 1 :
											    0;
			}
			if(Tick < 2 && !Flight.m_SettingUp && (!Flight.m_AledStage || Flight.m_AledStage == 4))
			{
				const auto *pCore = pM->Core();
				if(Action == 1 && pCore->m_HookState != HOOK_RETRACTED && !(pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() != R.m_DummyId) && distance(pM->Core()->m_Pos, pD->Core()->m_Pos) > 60.f)
					Main.m_Hook = 1;
				if(Action == 2 && R.m_ChainCount <= 1)
					Main.m_Hook = 0;
				if(Action == 3)
				{
					Main.m_Fire = ReleaseFire(pM->LatestInput()->m_Fire);
					Dummy.m_Fire = ReleaseFire(pD->LatestInput()->m_Fire);
				}
				if(Action == 4 && Style.m_Technique != HOOK && distance(pM->Core()->m_Pos, pD->Core()->m_Pos) < 62 && pD->GetReloadTimer() == 0 && !pD->HammerHitDisabled() && Dummy.m_WantedWeapon == WEAPON_HAMMER + 1)
					Fire(Dummy, true);
			}
			if(R.m_ChainCount > 1)
			{
				// A crowded start can put a tail inside the primary hammer's hitbox.
				// Wait for separation rather than launching that tee sideways into freeze.
				auto GuardHammer = [&](CCharacter *pHammer, CNetObj_PlayerInput &In) {
					if(!(In.m_Fire & 1) || In.m_WantedWeapon != WEAPON_HAMMER + 1)
						return;
					const vec2 Direction = normalize(vec2(In.m_TargetX, In.m_TargetY));
					const vec2 Origin = pHammer->Core()->m_Pos + Direction * pHammer->GetProximityRadius() * .75f;
					for(int i = 1; i < R.m_ChainCount; ++i)
						if(auto *pTail = m_Simulation.GetCharacterById(R.m_aChain[i]))
							if(pHammer->CanCollide(R.m_aChain[i]) && distance(Origin, pTail->Core()->m_Pos) < pHammer->GetProximityRadius() * .5f + pTail->GetProximityRadius() + 2.f)
							{
								In.m_Fire = ReleaseFire(pHammer->LatestInput()->m_Fire);
								return;
							}
				};
				GuardHammer(pM, Main);
				GuardHammer(pD, Dummy);
				const int PairDirection = Dummy.m_Direction;
				ChainInput(m_Simulation, R.m_DummyId, R.m_aChain[1], R.m_MainId, Dummy);
				Dummy.m_Direction = PairDirection; // Primary pair steers together; lower links are passive.
				for(int i = 1; i < R.m_ChainCount; ++i)
				{
					const int Id = R.m_aChain[i];
					auto &In = ChainInputs[Id];
					In.m_Jump = 0;
					In.m_Fire = ReleaseFire(In.m_Fire);
					ChainInput(m_Simulation, Id, i + 1 < R.m_ChainCount ? R.m_aChain[i + 1] : -1, R.m_aChain[i - 1], In);
				}
			}
			if(Tick == 0)
			{
				if(R.m_ChainCount > 1)
					FirstChain = ChainInputs;
				FirstFlight = Flight;
				FirstMain = Main;
				FirstDummy = Dummy;
			}
			if(R.m_ChainCount <= 1)
			{
				if(R.m_DummyId < R.m_MainId)
					pD->OnDirectInput(&Dummy);
				pM->OnDirectInput(&Main);
				if(R.m_DummyId >= R.m_MainId)
					pD->OnDirectInput(&Dummy);
			}
			else
				for(int i = 0; i < ControlledCount; ++i)
				{
					const int Id = ControlledIds[i];
					auto *pIn = Id == R.m_MainId ? &Main : Id == R.m_DummyId ? &Dummy :
												   &ChainInputs[Id];
					if(auto *pC = m_Simulation.GetCharacterById(Id))
						pC->OnDirectInput(pIn);
				}
			++m_Simulation.m_GameTick;
			pM->OnPredictedInput(&Main);
			pD->OnPredictedInput(&Dummy);
			for(int i = 1; i < R.m_ChainCount; ++i)
				if(auto *pC = m_Simulation.GetCharacterById(R.m_aChain[i]))
					pC->OnPredictedInput(&ChainInputs[R.m_aChain[i]]);
			m_Simulation.Tick();
			for(int i = 1; i < R.m_ChainCount; ++i)
			{
				const int Id = R.m_aChain[i];
				auto *pC = m_Simulation.GetCharacterById(Id), *pOriginal = World.GetCharacterById(Id);
				if(!pC)
				{
					Cost += 1e9f;
					continue;
				}
				if(pOriginal && !Frozen(pOriginal) && Frozen(pC))
					Cost += 1e7f;
				// A hook chain stores lateral momentum after the pilot stops.
				// Penalize the coast toward freeze, before actual tile contact.
				const vec2 TailPos = pC->Core()->m_Pos;
				const float TailVX = pC->Core()->m_Vel.x;
				if(FreezePrediction::At(m_Simulation, Id, TailPos + vec2(TailVX * 12.f, 0)))
					Cost += 1e5f;
				Cost += Square(TailPos.x - pM->Core()->m_Pos.x) * .08f / Horizon;
				if(auto *pPrevious = m_Simulation.GetCharacterById(R.m_aChain[i - 1]))
				{
					const vec2 Delta = pC->Core()->m_Pos - pPrevious->Core()->m_Pos;
					Cost += Square(std::max(0.f, length(Delta) - 240.f)) * 4.f;
				}
			}
			pM = m_Simulation.GetCharacterById(R.m_MainId);
			pD = m_Simulation.GetCharacterById(R.m_DummyId);
			if(!pM || !pD)
			{
				Cost += 1e9f;
				break;
			}
			const bool NewFreeze = (!MainFrozen && Frozen(pM)) || (!DummyFrozen && Frozen(pD));
			const bool DeliberateAled = R.m_Aled && Flight.m_AledStage && Flight.m_AledStage != 4 && !pM->Core()->m_DeepFrozen && !pD->Core()->m_DeepFrozen && !pM->Core()->m_LiveFrozen && !pD->Core()->m_LiveFrozen;
			if(NewFreeze && (!DeliberateAled || (Frozen(pM) && Frozen(pD))))
			{
				Cost += 1e8f + (Horizon - Tick) * 1e6f;
				break;
			}
			if(NewFreeze)
				Cost += 150; // transient freeze is allowed only with a rescuer
			if(Tick == Horizon - 1 && (Frozen(pM) || Frozen(pD)))
				Cost += 2e7f;
			const vec2 MP = pM->Core()->m_Pos, DP = pD->Core()->m_Pos;
			const vec2 Error = MP - R.m_Goal;
			// Balanced x/y weights: the old 1.5x x-bias made the pair
			// cruise sideways first and climb late ("slow pseudo fly").
			Cost += (Square(std::clamp(Error.x, -1000.f, 1000.f)) + Square(std::clamp(Error.y, -1000.f, 1000.f)) * 1.15f) / float(Horizon);
			if(Flight.m_AledStage != 4)
				Cost += Square(MP.x - DP.x) * .45f;
			else
			{
				const float Gap = DP.y - MP.y;
				Cost += Square(std::max(0.f, 24.f - Gap)) * 10.f + Square(std::max(0.f, Gap - 45.f)) * 5.f;
			}
			const float PairDistance = distance(MP, DP);
			if(Style.m_Technique != HOOK && Style.m_Technique != HAMMERHIT)
			{
				Cost += Square(std::max(0.f, PairDistance - std::max(120.f, Style.m_Gap + 25.f))) * .6f;
				Cost += Square(pM->Core()->m_Vel.y - pD->Core()->m_Vel.y) * .8f;
				// Symmetric straight flight: the pair shares one horizontal speed.
				// A velocity split reads as the tees pulling the formation apart.
				Cost += Square(pM->Core()->m_Vel.x - pD->Core()->m_Vel.x) * .5f;
			}
			if(PairDistance > 180)
				Cost += Square(PairDistance - 180) * 10.f;
			if(PairDistance < 39 && !pM->Core()->m_CollisionDisabled)
			{
				// Body contact is unrecoverable for the formation: the tees shove
				// each other off balance (often into freeze). Treat a near-touch
				// as a hard failure instead of a mild inconvenience.
				Cost += PairDistance < 35.f ? 30000.f : 3000.f;
			}
			if(Style.m_Technique != HOOK && Style.m_Technique != HAMMERHIT && MP.y > DP.y)
				Cost += Square(MP.y - DP.y) * .3f;
			if(Tick == Horizon - 1)
			{
				Cost += Square(Error.x) * 2.f + Square(Error.y) * 2.f;
				// Punish only velocity pointing AWAY from the goal.
				// The old blanket |vx|/|vy| penalties taxed every fast
				// approach and made long flights brake mid-air.
				const float AwayVX = pM->Core()->m_Vel.x * (Error.x >= 0.f ? 1.f : -1.f);
				const float AwayVY = pM->Core()->m_Vel.y * (Error.y >= 0.f ? 1.f : -1.f);
				if(std::abs(Error.y) < 90)
					Cost += Square(std::max(0.f, AwayVY)) * 30.f;
				Cost += Square(std::max(0.f, AwayVX)) * 15.f;
			}
			// Beam pruning: a trajectory that is already far behind the
			// best at half horizon cannot recover. Drop it instead of
			// paying the full simulation on busy maps.
			if(Tick == Horizon / 2 && Cost > Best * 1.6f + 20000.f)
			{
				Cost += 1e7f;
				break;
			}
		}
		PreviousCost = time_get_impl() - CandidateStart;
		++Out.m_Candidates;
		// Strict comparison retains the neutral/mirrored input policy in exact ties.
		if(Cost < Best)
		{
			Best = Cost;
			if(R.m_ChainCount > 1)
				Out.m_aChainInputs = FirstChain;
			Out.m_aChainControlled.fill(false);
			for(int i = 1; i < R.m_ChainCount; ++i)
				Out.m_aChainControlled[R.m_aChain[i]] = true;
			Out.m_StyleIndex = Candidates[Index].m_StyleIndex;
			Out.m_Action = Action;
			Out.m_UpperId = R.m_MainId;
			Out.m_SettingUp = FirstFlight.m_SettingUp;
			Out.m_AledStage = FirstFlight.m_AledStage;
			BestFlight = FirstFlight;
			Out.m_Main = FirstMain;
			Out.m_Dummy = FirstDummy;
			Out.m_Technique = Style.m_Technique;
			Out.m_Cost = Cost;
		}
	}
	if(!std::isfinite(Best))
	{
		Reset();
		return false;
	}
	GuardPairGap(*pSearch, m_Simulation, R, Out, BestFlight);
	Out.m_Unavailable = !RequestedAvailable;
	Out.m_Milliseconds = float(time_get_impl() - Start) * 1000.f / float(time_freq());
	m_Tick = World.m_GameTick;
	m_MainId = R.m_MainId;
	m_DummyId = R.m_DummyId;
	m_Requested = R.m_Technique;
	m_Goal = R.m_Goal;
	m_Copy = R.m_Copy;
	m_Triple = R.m_Triple;
	m_Aled = R.m_Aled;
	m_ChainCount = R.m_ChainCount;
	m_aChain = R.m_aChain;
	m_CopyDirection = R.m_Main.m_Direction;
	m_Flight = BestFlight;
	m_SearchResult = Result = Out;
	return true;
}

void CMioFlyController::ChainInput(CGameWorld &World, int Id, int NextId, int PreviousId, CNetObj_PlayerInput &Input)
{
	auto *pChar = World.GetCharacterById(Id);
	if(!pChar)
	{
		Input.m_Hook = 0;
		return;
	}
	auto *pCore = pChar->Core();
	Input.m_Direction = 0; // Passive chain tails: no alternating A/D, including the last tee.
	const auto *pNext = World.GetCharacterById(NextId);
	if(!pNext || !pChar->CanCollide(NextId) || pCore->m_HookHitDisabled)
	{
		Input.m_Hook = 0;
		return;
	}
	const vec2 Delta = pNext->Core()->m_Pos - pCore->m_Pos;
	const bool Held = pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() == NextId;
	if(Held)
	{
		Input.m_Hook = 1;
		// Hanging on a taut hook to the tee below: stop steering. Pressing
		// A/D against the hook spring is what rocked the chain side to side;
		// the hook itself keeps the tee aligned under the one above.
		Input.m_Direction = 0;
		return;
	} // keep hammer aim independent of an already attached hook
	const auto *pPrevious = World.GetCharacterById(PreviousId);
	if(!pPrevious || pPrevious->Core()->HookedPlayer() != Id)
	{
		Input.m_Hook = 0;
		return;
	}
	// Let each preceding tee lift above the next one before adding its mass.
	// Hooking a packed ground spawn all at once can launch the pair sideways.
	if(Delta.y < 32.f)
	{
		Input.m_Hook = 0;
		return;
	}
	const bool Retry = pCore->m_HookState == HOOK_RETRACTED || pCore->m_HookState == HOOK_RETRACT_START || (pCore->m_HookState == HOOK_GRABBED && pCore->HookedPlayer() != NextId);
	vec2 Hit, Before;
	if(Retry || length(Delta) > pCore->m_Tuning.m_HookLength || World.Collision()->IntersectLineTeleHook(pCore->m_Pos, pNext->Core()->m_Pos, &Hit, &Before))
	{
		Input.m_Hook = 0;
		return;
	}
	// A hammer strike must still face the pilot; acquire the next hook between strikes.
	if(Input.m_Fire & 1)
	{
		Input.m_Hook = 0;
		return;
	}
	Aim(Input, Delta);
	Input.m_Hook = 1;
}
