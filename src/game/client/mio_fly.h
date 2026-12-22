#ifndef GAME_CLIENT_MIO_FLY_H
#define GAME_CLIENT_MIO_FLY_H
#include <base/math.h>

#include <game/collision.h>
#include <game/gamecore.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>

// Identical policy for mirrored positions/velocities. Active braking is based on
// tuned acceleration, rather than a fixed air-friction coast multiplier.
inline int MioFlyDirection(float Error, float Velocity, float Accel)
{
	const float Speed = std::abs(Velocity);
	const float Stop = Speed * Speed / (2 * std::max(0.1f, Accel)) + Speed * 2;
	if(Speed > 0.45f && (Error * Velocity <= 0 || std::abs(Error) <= Stop + 8))
		return Velocity > 0 ? -1 : 1;
	return Error > 8 ? 1 : Error < -8 ? -1 :
					    0;
}
// Tie-breaking mirrors with the scene; a left-first loop would bias the pair.
inline int MioFlySafeDirection(int Desired, int Left, int Neutral, int Right, float Error, float Velocity)
{
	const int DesiredTime = Desired < 0 ? Left : Desired > 0 ? Right :
								   Neutral;
	const int BestTime = std::max({Left, Neutral, Right});
	if(DesiredTime == BestTime)
		return Desired;
	if(Neutral == BestTime)
		return 0;
	if(Left > Right)
		return -1;
	if(Right > Left)
		return 1;
	const float Preference = std::abs(Velocity) > 0.45f ? -Velocity : Error;
	return Preference > 0 ? 1 : Preference < 0 ? -1 :
						     0;
}
inline bool MioFlyFreezeAt(CCollision *pCollision, vec2 Pos)
{
	const int Index = pCollision->GetPureMapIndex(Pos);
	if(Index < 0)
		return false;
	const int Tile = pCollision->GetTileIndex(Index), Front = pCollision->GetFrontTileIndex(Index);
	return Tile == TILE_FREEZE || Tile == TILE_DFREEZE || Tile == TILE_LFREEZE || Front == TILE_FREEZE || Front == TILE_DFREEZE || Front == TILE_LFREEZE;
}
inline int MioFlyFirstFreezeTick(CCollision *pCollision, vec2 Pos, vec2 Vel, int Direction, const CTuningParams &Tune, bool Grounded)
{
	const float Accel = Grounded ? float(Tune.m_GroundControlAccel) : float(Tune.m_AirControlAccel);
	const float Friction = Grounded ? float(Tune.m_GroundFriction) : float(Tune.m_AirFriction);
	const float MaxSpeed = std::max(0.f, Grounded ? float(Tune.m_GroundControlSpeed) : float(Tune.m_AirControlSpeed));
	for(int Tick = 0; Tick < 14; ++Tick)
	{
		for(const vec2 Offset : {vec2(0, 0), vec2(-14, -14), vec2(14, -14), vec2(-14, 14), vec2(14, 14)})
			if(MioFlyFreezeAt(pCollision, Pos + Offset))
				return Tick;
		if(Direction == 0)
			Vel.x *= Friction;
		else if(Vel.x * Direction < MaxSpeed)
			Vel.x = Direction > 0 ? std::min(MaxSpeed, Vel.x + Accel) : std::max(-MaxSpeed, Vel.x - Accel);
		if(!Grounded)
			Vel.y += float(Tune.m_Gravity);
		vec2 Next = Pos + Vel;
		if(pCollision->CheckPoint(vec2(Next.x + (Vel.x > 0 ? 14.f : -14.f), Pos.y)))
			Next.x = Pos.x;
		if(pCollision->CheckPoint(Next + vec2(0, 14)))
		{
			Next.y = Pos.y;
			Vel.y = 0;
			Grounded = true;
		}
		Pos = Next;
	}
	return 14;
}
#endif
