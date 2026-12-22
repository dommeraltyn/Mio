#ifndef GAME_CLIENT_COMPONENTS_MIO_BLOCK_API_H
#define GAME_CLIENT_COMPONENTS_MIO_BLOCK_API_H
#include "mio_bots.h"
#include "mio_block_api_status.h"
#include "mio_block_planner.h"
#include <engine/external/json-parser/json.h>
#include <engine/shared/http.h>
#include <string>

namespace MioBlock
{
inline void CancelApi(SMioBlockState &State)
{
	if(State.m_pApiRequest)
		State.m_pApiRequest->Abort();
	State.m_pApiRequest.reset();
	State.m_ApiTick = State.m_ApiWorldTick = -1;
}

// Versioned JSON action bridge. A slow remote service never stalls the game:
// native planning continues and replies older than two server ticks expire.
inline bool Api(IHttp *pHttp, CGameWorld &World, int Id, int Target, const bool *pOwn,
	int Tick, int Slot, int PingMs, int PredictedLead, SMioBlockState &State, CNetObj_PlayerInput &Input)
{
	const auto &Settings = g_MioBots;
	const char *pUrl = Settings.m_aApiUrl;
	const bool Local = str_startswith(pUrl, "http://127.0.0.1:") || str_startswith(pUrl, "http://localhost:") || str_startswith(pUrl, "http://[::1]:");
	if(!Settings.m_ApiEnabled || !pHttp || !pUrl[0] || (!Local && !str_startswith(pUrl, "https://")))
	{
		g_ApiDiagnostics.m_Status = !Settings.m_ApiEnabled ? EApiStatus::IDLE : !pUrl[0] ? EApiStatus::MISSING_URL : EApiStatus::INVALID_URL;
		CancelApi(State);
		return false;
	}
	bool Accepted = false;
	if(State.m_pApiRequest)
	{
		if(Tick < State.m_ApiTick || Tick - State.m_ApiTick > INTERVAL || str_comp(pUrl, State.m_aApiRequestUrl))
		{
			g_ApiDiagnostics.m_Status = EApiStatus::EXPIRED;
			CancelApi(State);
		}
		else if(State.m_pApiRequest->Done())
		{
			const auto &Request = State.m_pApiRequest;
			const bool Success = Request->State() == EHttpState::DONE;
			const int HttpStatus = Success ? Request->StatusCode() : 0;
			g_ApiDiagnostics.m_HttpStatus = HttpStatus;
			g_ApiDiagnostics.m_Status = Success && HttpStatus == 200 ? EApiStatus::INVALID_ACTION : EApiStatus::HTTP_ERROR;
			json_value *pJson = Success && HttpStatus == 200 ? Request->ResultJson() : nullptr;
			if(pJson && pJson->type == json_object)
			{
				const char *apNames[] = {"tick", "direction", "jump", "hook", "fire", "target_x", "target_y"};
				bool Valid = true;
				for(const char *pName : apNames)
					Valid &= (*pJson)[pName].type == json_integer;
				if(Valid && (*pJson)["tick"].u.integer == State.m_ApiWorldTick)
				{
					auto Proposed = Input;
					auto Read = [&](const char *pName, int Min, int Max) {
						return int(std::clamp((*pJson)[pName].u.integer, (json_int_t)Min, (json_int_t)Max));
					};
					Proposed.m_Direction = Read("direction", -1, 1);
					Proposed.m_Jump = Read("jump", 0, 1);
					Proposed.m_Hook = Read("hook", 0, 1);
					Proposed.m_TargetX = Read("target_x", -10000, 10000);
					Proposed.m_TargetY = Read("target_y", -10000, 10000);
					if(!Proposed.m_TargetX && !Proposed.m_TargetY) Proposed.m_TargetY = -1;
					Proposed.m_WantedWeapon = WEAPON_HAMMER + 1;
					const int Fire = Read("fire", 0, 1);
					if((Proposed.m_Fire & 1) != Fire) Proposed.m_Fire = (Proposed.m_Fire + 1) & INPUT_STATE_MASK;
					auto *pLocal = World.GetCharacterById(Id);
					vec2 Hit;
					auto *pHit = World.IntersectCharacter(pLocal->Core()->m_Pos,
						pLocal->Core()->m_Pos + normalize(vec2(Proposed.m_TargetX, Proposed.m_TargetY)) * float(pLocal->Core()->m_Tuning.m_HookLength), 0.f, Hit, pLocal, Id);
					const int Hooked = pLocal->Core()->HookedPlayer();
					if((Hooked >= 0 && Hooked < MAX_CLIENTS && pOwn[Hooked]) || (pHit && pOwn[pHit->GetCid()])) Proposed.m_Hook = 0;
					if(Recoverable(World, Id, Proposed, 1) && Recoverable(World, Id, Proposed))
					{
						Input = Proposed; Accepted = true;
						g_ApiDiagnostics.m_Status = EApiStatus::ACCEPTED;
						++g_ApiDiagnostics.m_Accepted;
					}
					else
						g_ApiDiagnostics.m_Status = EApiStatus::UNSAFE_ACTION;
				}
			}
			if(pJson) json_value_free(pJson);
			State.m_pApiRequest.reset();
		}
	}
	if(!State.m_pApiRequest && (State.m_ApiTick < 0 || Tick - State.m_ApiTick >= INTERVAL))
	{
		char aBuf[512];
		str_format(aBuf, sizeof(aBuf), "{\"version\":1,\"tick\":%d,\"slot\":%d,\"self\":%d,\"target\":%d,\"ping_ms\":%d,\"predicted_lead_ticks\":%d,\"horizon\":27,\"interval\":2,\"players\":[",
			World.m_GameTick, Slot, Id, Target, PingMs, std::max(0, PredictedLead));
		std::string Body = aBuf;
		const vec2 Origin = World.GetCharacterById(Id)->Core()->m_Pos;
		bool First = true;
		for(int Other = 0; Other < MAX_CLIENTS; ++Other)
			if(auto *pChar = World.GetCharacterById(Other))
			{
				if(distance(Origin, pChar->Core()->m_Pos) > 1600.f) continue;
				const auto *pCore = pChar->Core();
				str_format(aBuf, sizeof(aBuf), "%s{\"id\":%d,\"own\":%d,\"x\":%.3f,\"y\":%.3f,\"vx\":%.3f,\"vy\":%.3f,\"hook_state\":%d,\"hooked\":%d,\"hook_x\":%.3f,\"hook_y\":%.3f,\"frozen\":%d}",
					First ? "" : ",", Other, int(pOwn[Other]), pCore->m_Pos.x, pCore->m_Pos.y, pCore->m_Vel.x, pCore->m_Vel.y,
					pCore->m_HookState, pCore->HookedPlayer(), pCore->m_HookPos.x, pCore->m_HookPos.y, int(FreezePrediction::Frozen(*pChar)));
				Body += aBuf; First = false;
			}
		Body += "],\"tiles\":[";
		First = true;
		auto *pCol = World.Collision();
		for(int y = std::max(0, int(Origin.y / 32) - 20); y < std::min(pCol->GetHeight(), int(Origin.y / 32) + 21); ++y)
			for(int x = std::max(0, int(Origin.x / 32) - 20); x < std::min(pCol->GetWidth(), int(Origin.x / 32) + 21); ++x)
			{
				const int Index = y * pCol->GetWidth() + x;
				const int Game = pCol->GetTileIndex(Index), Front = pCol->GetFrontTileIndex(Index), Switch = pCol->GetSwitchType(Index);
				if(!Game && !Front && !Switch) continue;
				str_format(aBuf, sizeof(aBuf), "%s[%d,%d,%d,%d,%d,%d]", First ? "" : ",", x, y, Game, Front, Switch, int(FreezePrediction::At(World, Id, vec2(x * 32.f + 16, y * 32.f + 16))));
				Body += aBuf; First = false;
			}
		Body += "]}";
		std::shared_ptr<CHttpRequest> Request = HttpPostJson(pUrl, Body.c_str());
		Request->Sensitive(); Request->LogProgress(HTTPLOG::NONE);
		Request->FailOnErrorStatus(false);
		Request->MaxResponseSize(4096); Request->Timeout(CTimeout{100, 200, 0, 0});
		Request->Proxy(Settings.m_aApiProxy);
		if(Settings.m_aApiToken[0] && !str_find(Settings.m_aApiToken, "\r") && !str_find(Settings.m_aApiToken, "\n"))
			Request->HeaderString("Authorization", (std::string("Bearer ") + Settings.m_aApiToken).c_str());
		str_copy(State.m_aApiRequestUrl, pUrl);
		State.m_ApiTick = Tick; State.m_ApiWorldTick = World.m_GameTick;
		State.m_pApiRequest = Request;
		if(g_ApiDiagnostics.m_Requests == 0 || g_ApiDiagnostics.m_Status == EApiStatus::IDLE ||
			g_ApiDiagnostics.m_Status == EApiStatus::MISSING_URL || g_ApiDiagnostics.m_Status == EApiStatus::INVALID_URL)
			g_ApiDiagnostics.m_Status = EApiStatus::WAITING;
		++g_ApiDiagnostics.m_Requests;
		pHttp->Run(Request);
	}
	return Accepted;
}
}
#endif
