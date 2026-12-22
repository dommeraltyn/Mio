#ifndef GAME_CLIENT_PREDICTION_FREEZE_UTILS_H
#define GAME_CLIENT_PREDICTION_FREEZE_UTILS_H
#include <base/time.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>

namespace FreezePrediction
{
	inline bool Tile(int Value)
	{
		return Value == TILE_FREEZE || Value == TILE_DFREEZE || Value == TILE_LFREEZE;
	}
	inline bool Frozen(const CCharacter &Char)
	{
		return Char.m_FreezeTime != 0 || Char.Core()->m_DeepFrozen || Char.Core()->m_LiveFrozen;
	}
	inline bool At(CGameWorld &World, int ClientId, vec2 Pos)
	{
		auto *pCollision = World.Collision();
		const int Index = pCollision->GetPureMapIndex(Pos);
		if(Index < 0)
			return false;
		if(Tile(pCollision->GetTileIndex(Index)) || Tile(pCollision->GetFrontTileIndex(Index)))
			return true;
		if(!Tile(pCollision->GetSwitchType(Index)))
			return false;
		const int Number = pCollision->GetSwitchNumber(Index);
		auto *pChar = World.GetCharacterById(ClientId);
		const auto &Switchers = World.Switchers();
		if(Number == 0)
			return true;
		if(!pChar || Number >= int(Switchers.size()))
			return true;
		const int Team = pChar->Team();
		return Team != TEAM_SUPER && Switchers[Number].m_aStatus[Team];
	}
	inline bool Touches(CGameWorld &World, int ClientId, vec2 From, vec2 To, float Margin = 2.f)
	{
		// DDNet freezes on centre tile contact, not the solid collision box.
		// The old 14-unit inflation rejected valid Gores hook/edge passages.
		// Trace the native crossed tiles, then retain a small rounding margin.
		if(At(World, ClientId, From) || At(World, ClientId, To))
			return true;
		for(const int Index : World.Collision()->GetMapIndices(From, To))
			if(At(World, ClientId, World.Collision()->GetPos(Index)))
				return true;
		const vec2 Offsets[] = {vec2(0, 0), vec2(-Margin, 0), vec2(Margin, 0), vec2(0, -Margin), vec2(0, Margin), vec2(-Margin, -Margin), vec2(Margin, -Margin), vec2(-Margin, Margin), vec2(Margin, Margin)};
		const int Steps = std::clamp(int(std::ceil(distance(From, To) / 4.f)), 1, 256);
		for(int Step = 0; Step <= Steps; ++Step)
			for(const vec2 Offset : Offsets)
				if(At(World, ClientId, mix(From, To, float(Step) / Steps) + Offset))
					return true;
		return false;
	}
	// Playback releases movement/hook after its last input. A route ending in
	// mid-air or at an icy ledge is not safe merely because its last tick is clear.
	template<typename F>
	inline bool SafeAfterRelease(CGameWorld &Source, int ClientId, const CNetObj_PlayerInput &Last, F Step)
	{
		CGameWorld Check;
		Check.CopyWorldClean(&Source);
		Check.m_LocalClientId = ClientId;
		Check.m_WorldConfig.m_PredictFreeze = true;
		Check.m_WorldConfig.m_PredictTiles = true;
		Check.m_WorldConfig.m_PredictEvents = false;
		Check.m_PredictedEvents.clear();
		CNetObj_PlayerInput Released = Last;
		Released.m_Direction = Released.m_Jump = Released.m_Hook = 0;
		Released.m_Fire = (Released.m_Fire + (Released.m_Fire & 1)) & INPUT_STATE_MASK;
		auto *pChar = Check.GetCharacterById(ClientId);
		if(!pChar || Frozen(*pChar) || Touches(Check, ClientId, pChar->Core()->m_Pos, pChar->Core()->m_Pos))
			return false;
		int StableTicks = 0;
		for(int Tick = 0; Tick < SERVER_TICK_SPEED * 3; ++Tick)
		{
			const vec2 Before = pChar->Core()->m_Pos;
			if(!Step(Check, Released, Tick))
				return false;
			pChar = Check.GetCharacterById(ClientId);
			if(!pChar)
				return false;
			const vec2 Pos = pChar->Core()->m_Pos;
			auto *pCollision = Check.Collision();
			if(Pos.x < 0 || Pos.y < 0 || Pos.x >= pCollision->GetWidth() * 32.f || Pos.y >= pCollision->GetHeight() * 32.f)
				return false;
			const int Index = pCollision->GetPureMapIndex(Pos);
			if(Frozen(*pChar) || Touches(Check, ClientId, Before, Pos) ||
				pCollision->GetTileIndex(Index) == TILE_DEATH || pCollision->GetFrontTileIndex(Index) == TILE_DEATH ||
				pCollision->IsTeleport(Index) || pCollision->IsEvilTeleport(Index) || pCollision->IsCheckTeleport(Index) || pCollision->IsCheckEvilTeleport(Index))
				return false;
			// Do not accept a tee balanced on the last pixel of a ledge.
			const float FootY = Pos.y + CCharacterCore::PhysicalSize() * .5f + 5.f;
			const float HalfSupport = CCharacterCore::PhysicalSize() * .25f;
			const auto Supported = [&](float X) {
				const vec2 Foot(X, FootY);
				return pCollision->CheckPoint(Foot) || (pCollision->GetMoveRestrictions(Foot, 0.f) & CANTMOVE_DOWN) != 0;
			};
			const bool StableGround = pChar->IsGrounded() && Supported(Pos.x - HalfSupport) && Supported(Pos.x + HalfSupport);
			StableTicks = StableGround && length(pChar->Core()->m_Vel) < .1f ? StableTicks + 1 : 0;
		}
		return StableTicks >= SERVER_TICK_SPEED / 5;
	}

	// A model's proposed input is never trusted to label a tile as unfreeze.
	// Keep the original input when its native trajectory is safe; otherwise
	// compare braking/jump/release alternatives without changing the live world.
	struct SGuardOptions
	{
		bool m_Freeze = true, m_Kill = false, m_Tele = false;
		bool m_Direction = true, m_Jump = true, m_Hook = true;
		bool m_HookAssist = false;
		bool m_Strict = false;
		int m_Horizon = 20;
		float m_HookRange = 380.f;
		float m_AimFov = 360.f;
		int m_AimAngles = 12;
	};

	inline bool Guard(CGameWorld &Source, int ClientId, CNetObj_PlayerInput &Input, vec2 Goal, const SGuardOptions &Options = {})
	{
		auto *Root=Source.GetCharacterById(ClientId);
		if(!Root || Frozen(*Root) || !Source.Collision()) return false;
		const vec2 Origin=Root->Core()->m_Pos;
		const int Horizon=std::clamp(Options.m_Horizon,12,40);
		struct SAction { CNetObj_PlayerInput m_Input; bool m_Rehook=false; };
		SAction Actions[64]; int Count=1;
		Actions[0]={Input,false};
		const int Brake=Root->Core()->m_Vel.x>.5f?-1:Root->Core()->m_Vel.x<-.5f?1:0;
		auto Add=[&](CNetObj_PlayerInput Proposed,bool Rehook=false) {
			if(Count>=64) return;
			for(int i=0;i<Count;++i) if(Actions[i].m_Rehook==Rehook && mem_comp(&Actions[i].m_Input,&Proposed,sizeof(Proposed))==0) return;
			Actions[Count++]={Proposed,Rehook};
		};
		// First compare braking and jumping; hook rays are inserted after danger is proven.
		for(int Dir:{Brake,0,Input.m_Direction,-1,1}) for(int Jump=0;Jump<(Options.m_Jump?2:1);++Jump) {
			auto Proposed=Input;
			if(Options.m_Direction) Proposed.m_Direction=Dir;
			if(Options.m_Jump) Proposed.m_Jump=Jump;
			Add(Proposed);
			if(Options.m_Hook && Input.m_Hook) { Proposed.m_Hook=0; Add(Proposed); }
		}
		CGameWorld Simulation,LocalSource;
		CNetObj_PlayerInput Best=Input;
		bool BestRehook=false; float BestCost=1e30f;
		const int64_t Started=time_get_impl();
		for(int Candidate=0;Candidate<Count;++Candidate) {
			if(Candidate>3 && time_get_impl()-Started>time_freq()*2/1000) break;
			Simulation.CopyWorldClean(Candidate?&LocalSource:&Source);
			Simulation.m_LocalClientId=ClientId;
			Simulation.m_WorldConfig.m_PredictFreeze=true;
			Simulation.m_WorldConfig.m_PredictTiles=true;
			Simulation.m_WorldConfig.m_PredictEvents=false;
			Simulation.m_PredictedEvents.clear();
			const auto Action=Actions[Candidate];
			vec2 Pos=Origin; bool Hazard=false; float Cost=0.f;
			for(int Tick=0;Tick<Horizon;++Tick) {
				auto *Char=Simulation.GetCharacterById(ClientId);
				if(!Char) { Hazard=true; Cost=1e9f; break; }
				auto In=Action.m_Input;
				if(Action.m_Rehook && Tick==0) In.m_Hook=0;
				Char->OnDirectInput(&In); ++Simulation.m_GameTick;
				Char->OnPredictedInput(&In);
				const vec2 Prev=Pos; Simulation.Tick(); Char=Simulation.GetCharacterById(ClientId);
				if(!Char) { Hazard=true; Cost=1e9f; break; }
				Pos=Char->Core()->m_Pos;
				auto *Collision=Simulation.Collision();
				Hazard=Options.m_Freeze && (Frozen(*Char) || Touches(Simulation,ClientId,Prev,Pos,Options.m_Strict?5.f:2.f));
				const int Steps=std::clamp(int(distance(Prev,Pos)/8.f)+1,1,32);
				for(int n=0;n<=Steps && !Hazard && (Options.m_Kill || Options.m_Tele);++n) {
					const vec2 P=mix(Prev,Pos,float(n)/Steps); const int Index=Collision->GetPureMapIndex(P);
					if(Options.m_Tele) Hazard |= Collision->IsTeleport(Index) || Collision->IsEvilTeleport(Index) || Collision->IsCheckTeleport(Index) || Collision->IsCheckEvilTeleport(Index);
					if(Options.m_Kill) for(vec2 Corner:{vec2(-9,-9),vec2(9,-9),vec2(-9,9),vec2(9,9)})
						Hazard |= Collision->GetCollisionAt(P.x+Corner.x,P.y+Corner.y)==TILE_DEATH || Collision->GetFrontCollisionAt(P.x+Corner.x,P.y+Corner.y)==TILE_DEATH;
				}
				if(Hazard) { Cost=1e8f+(Horizon-Tick)*1e6f; break; }
			}
			if(!Candidate && !Hazard) return false;
			if(!Hazard) {
				const auto &Proposed=Action.m_Input;
				Cost=distance(Pos,Goal)+(Proposed.m_Direction!=Input.m_Direction?6.f:0.f)+(Proposed.m_Jump!=Input.m_Jump?12.f:0.f)+(Proposed.m_Hook!=Input.m_Hook?10.f:0.f);
				if(Options.m_Strict) if(auto *Char=Simulation.GetCharacterById(ClientId)) Cost+=length(Char->Core()->m_Vel)*2.f;
			}
			if(Cost<BestCost) { BestCost=Cost; Best=Action.m_Input; BestRehook=Action.m_Rehook; }
			if(Candidate) continue;
			// Drop far-away tees from subsequent copies; their hooks cannot reach this rescue.
			LocalSource.CopyWorldClean(&Source);
			for(int Id=0;Id<MAX_CLIENTS;++Id) if(Id!=ClientId) if(auto *Char=LocalSource.GetCharacterById(Id))
				if(distance(Char->Core()->m_Pos,Origin)>2048.f) Char->Destroy();
			if(!Options.m_Hook || !Options.m_HookAssist) continue;
			struct SAnchor { vec2 m_Dir; float m_Score; } Anchors[40]; int NumAnchors=0;
			const float Range=std::min(std::max(Options.m_HookRange,320.f),float(Root->Core()->m_Tuning.m_HookLength));
			const int Rays=std::clamp(Options.m_AimAngles,16,36);
			// Emergency rescue is independent of the direction the mouse happens to face.
			for(int Ray=0;Ray<Rays;++Ray) {
				const vec2 Dir=direction(-pi/2.f+Ray*2.f*pi/Rays);
				vec2 Hit; const int Tile=Source.Collision()->IntersectLineTeleHook(Origin,Origin+Dir*Range,&Hit,nullptr);
				if(!Tile || Tile==TILE_NOHOOK || Tile==TILE_TELEINHOOK || distance(Origin,Hit)<20.f) continue;
				Anchors[NumAnchors++]={Dir,Dir.y*200.f+Dir.x*Root->Core()->m_Vel.x*3.f+distance(Origin,Hit)*.05f};
			}
			std::sort(Anchors,Anchors+NumAnchors,[](const auto &A,const auto &B) { return A.m_Score<B.m_Score; });
			const int MovementCount=Count;
			Count=1;
			SAction Movement[32]; int MovementSize=0;
			for(int i=1;i<MovementCount && MovementSize<32;++i) Movement[MovementSize++]=Actions[i];
            if(MovementSize) Add(Movement[0].m_Input,Movement[0].m_Rehook);
			for(int Ray=0;Ray<std::min(NumAnchors,8);++Ray) for(int Variant=0;Variant<3;++Variant) {
				auto Proposed=Input;
				Proposed.m_Hook=1; Proposed.m_TargetX=round_to_int(Anchors[Ray].m_Dir.x*1000.f); Proposed.m_TargetY=round_to_int(Anchors[Ray].m_Dir.y*1000.f);
				if(Variant && Options.m_Direction) Proposed.m_Direction=Variant==1?Brake:0;
				if(Variant==2 && Options.m_Jump) Proposed.m_Jump=1;
				const bool Rehook=Root->Core()->m_HookState!=HOOK_IDLE && Root->Core()->m_HookState!=HOOK_RETRACTED;
				Add(Proposed,Rehook);
			}
			for(int i=0;i<MovementSize;++i) Add(Movement[i].m_Input,Movement[i].m_Rehook);
		}
		Input=Best;
		if(BestRehook) Input.m_Hook=0; // release one tick before the new anchor can be launched
		return true;
	}

}
#endif
