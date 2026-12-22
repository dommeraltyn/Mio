#ifndef GAME_CLIENT_PREDICTION_AUTO_DRAG_H
#define GAME_CLIENT_PREDICTION_AUTO_DRAG_H

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>

#include <algorithm>
#include <cmath>

namespace MioAutoDrag
{
inline bool InBodyZone(vec2 Local, vec2 LocalVelocity, vec2 Target, vec2 TargetVelocity, float Radius)
{
    const vec2 Relative=Target-Local;
    const vec2 Next=Relative+(TargetVelocity-LocalVelocity)*2.f;
    vec2 Closest;
    if(!closest_point_on_line(Relative,Next,vec2(0,0),Closest)) Closest=Relative;
    return length(Closest)<=std::max(14.f,Radius);
}
// Trace the same discrete hook segments as the core, including the launch
// offset, tuning, terrain clipping and first tee hit (hook radius = 28 + 2).
inline bool Hits(CGameWorld &World, CCharacter *pLocal, int TargetId, vec2 Direction, float Reach, const vec2 *pTargetPosition = nullptr)
{
	const auto *pCore = pLocal->Core();
	const vec2 Origin = pCore->m_Pos;
	vec2 Start = Origin + Direction * (CCharacterCore::PhysicalSize() * 1.5f);
	const float Speed = std::max(1.f, float(pCore->m_Tuning.m_HookFireSpeed));
	const int Steps = std::clamp(int(std::ceil(Reach / Speed)) + 1, 1, 32);
	for(int Step = 0; Step < Steps; ++Step)
	{
		const float EndDistance = std::min(Reach, CCharacterCore::PhysicalSize() * 1.5f + Speed * (Step + 1));
		vec2 End = Origin + Direction * EndDistance;
		const int Tile = World.Collision()->IntersectLineTeleHook(Start, End, &End, nullptr);
		int FirstId = -1;
		float FirstDistance = 1e30f;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			auto *pOther = World.GetCharacterById(Id);
			if(!pOther || pOther == pLocal || !pLocal->CanCollide(Id)) continue;
			const vec2 Position = Id == TargetId && pTargetPosition ? *pTargetPosition : pOther->Core()->m_Pos;
			vec2 Closest;
			if(!closest_point_on_line(Start, End, Position, Closest) || distance(Closest, Position) >= CCharacterCore::PhysicalSize() + 2.f) continue;
			const float D = distance(Start, Position);
			if(D < FirstDistance) { FirstId = Id; FirstDistance = D; }
		}
		if(FirstId >= 0) return FirstId == TargetId;
		if(Tile || EndDistance >= Reach) return false;
		Start = End;
	}
	return false;
}

inline bool FindAim(CGameWorld &World, int LocalId, int TargetId, float Reach, vec2 Aim, float MinAlignment, vec2 &Out)
{
	auto *pLocal = World.GetCharacterById(LocalId), *pTarget = World.GetCharacterById(TargetId);
	if(!pLocal || !pTarget || !pLocal->CanCollide(TargetId)) return false;
	const vec2 Delta = pTarget->Core()->m_Pos - pLocal->Core()->m_Pos;
	const float Dist = length(Delta);
	if(Dist < .01f || Dist > Reach) return false;
	const float Flight = std::clamp(Dist / std::max(1.f, float(pLocal->Core()->m_Tuning.m_HookFireSpeed)), 0.f, 8.f);
	const vec2 Lead = Delta + pTarget->Core()->m_Vel * Flight;
	const vec2 Preferred = length(Lead) > .01f ? normalize(Lead) : normalize(Delta);
	float Best = -2;
	bool Found = false;
	for(int Bank = 0; Bank < (length(Lead - Delta) > .01f ? 2 : 1); ++Bank)
	{
		const vec2 Centre = Bank == 0 ? Lead : Delta;
		const vec2 TargetPosition = pLocal->Core()->m_Pos + Centre;
		const float D = length(Centre);
		if(D < .01f) continue;
		const vec2 To = Centre / D;
		const float Cone = std::asin(std::clamp(29.f / D, 0.f, 1.f));
		// Centre first, then alternating edges. Never replace a clear centre
		// with a tangent unnecessarily; quantize before checking the ray.
		for(int i = 0; i <= 16; ++i)
		{
			const float Angle = i == 0 ? 0.f : (i % 2 ? -1.f : 1.f) * ((i + 1) / 2) / 8.f * Cone;
			const float C = std::cos(Angle), S = std::sin(Angle);
			const vec2 Ray = normalize(vec2(round_to_int((To.x * C - To.y * S) * 1000), round_to_int((To.x * S + To.y * C) * 1000)));
			const float Score = dot(Preferred, Ray);
			if(dot(Aim, Ray) < MinAlignment || Score <= Best) continue;
			if(!Hits(World, pLocal, TargetId, Ray, Reach, &TargetPosition)) continue;
			Out = Ray;
			Best = Score;
			Found = true;
			if(Score > .999999f) return true;
		}
	}
	return Found;
}
}

#endif
