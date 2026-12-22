#ifndef GAME_CLIENT_COMPONENTS_MIO_CHAT_BOT_H
#define GAME_CLIENT_COMPONENTS_MIO_CHAT_BOT_H
#include "mio_block_api_status.h"
#include "mio_bots.h"
#include <engine/external/json-parser/json.h>
#include <engine/shared/http.h>
#include <engine/shared/jsonwriter.h>
#include <game/client/prediction/freeze_utils.h>
#include <array>
#include <vector>
#include <algorithm>
#include <base/time.h>
#include <cmath>
#include <memory>
#include <string>

namespace MioBlock
{
constexpr int CHAT_TIMEOUT_SECONDS = 30;
inline const char *TransportError(const char *pError)
{
	if(str_find_nocase(pError, "resolve proxy")) return "Proxy DNS failed; check the proxy address";
	if(str_find_nocase(pError, "resolve host")) return "DNS failed; check internet and DNS settings";
	if(str_find_nocase(pError, "timed out") || str_find_nocase(pError, "timeout")) return "Request timed out; check connection or proxy";
	if(str_find_nocase(pError, "certificate") || str_find_nocase(pError, "SSL") || str_find_nocase(pError, "TLS")) return "TLS/certificate error; check system clock and certificates";
	if(str_find_nocase(pError, "proxy")) return "Proxy connection failed; check proxy settings";
	if(str_find_nocase(pError, "connect")) return "Connection failed; check internet, firewall or proxy";
	return "Transport failed before HTTP response; check connection/proxy";
}
struct SChatAdvice
{
	int m_Target = -1;
	bool m_HasWaypoint = false;
	vec2 m_Waypoint{};
};
inline bool ParseChatAdvice(const json_value *pRoot, SChatAdvice &Advice)
{
	if(!pRoot || pRoot->type != json_object) return false;
	const auto &Choices = (*pRoot)["choices"];
	if(Choices.type != json_array || Choices.u.array.length == 0) return false;
	const auto &Content = Choices[0]["message"]["content"];
	if(Content.type != json_string || Content.u.string.length > 4096) return false;
	std::unique_ptr<json_value, decltype(&json_value_free)> Parsed(json_parse(Content.u.string.ptr, Content.u.string.length), json_value_free);
	if(!Parsed || Parsed->type != json_object || (*Parsed)["target_id"].type != json_integer) return false;
	const auto Target = (*Parsed)["target_id"].u.integer;
	if(Target < -1 || Target >= MAX_CLIENTS) return false;
	SChatAdvice Result;
	Result.m_Target = int(Target);
	const auto &X = (*Parsed)["waypoint_x"], &Y = (*Parsed)["waypoint_y"];
	if(X.type != json_none || Y.type != json_none)
	{
		auto Number = [](const json_value &V) { return V.type == json_integer || V.type == json_double; };
		if(!Number(X) || !Number(Y)) return false;
		const double Px = X.type == json_integer ? double(X.u.integer) : X.u.dbl;
		const double Py = Y.type == json_integer ? double(Y.u.integer) : Y.u.dbl;
		if(!std::isfinite(Px) || !std::isfinite(Py) || Px < 0 || Py < 0 || Px > 1000000 || Py > 1000000) return false;
		Result.m_HasWaypoint = true;
		Result.m_Waypoint = vec2(float(Px), float(Py));
	}
	if(Result.m_Target < 0 && !Result.m_HasWaypoint) return false;
	Advice = Result;
	return true;
}
inline std::string ChatBody(const char *pModel, const std::string &Observation)
{
	CJsonStringWriter Writer;
	Writer.BeginObject();
	Writer.WriteAttribute("model"); Writer.WriteStrValue(pModel);
	Writer.WriteAttribute("max_tokens"); Writer.WriteIntValue(256);
	Writer.WriteAttribute("response_format"); Writer.BeginObject();
	Writer.WriteAttribute("type"); Writer.WriteStrValue("json_object"); Writer.EndObject();
	Writer.WriteAttribute("messages"); Writer.BeginArray();
	Writer.BeginObject(); Writer.WriteAttribute("role"); Writer.WriteStrValue("system");
	Writer.WriteAttribute("content");
	Writer.WriteStrValue("You choose tactics for a DDNet block-game dummy. Local physics controls movement, hook and hammer every 40ms. "
		"Choose a nearby unfrozen enemy to pull or hammer into freeze, or a useful safe blocking position. "
		"Never target players with own=1. Positive y points down; coordinates are world pixels. "
		"Prefer stable ground beside freeze over standing in spawn or chasing a frozen enemy. "
		"Return only JSON: {\"target_id\":integer,\"waypoint_x\":number,\"waypoint_y\":number}. "
		"Use target_id=-1 if no enemy is suitable. A waypoint is optional if a target is chosen. "
		"Map points are [x,y,kind], kind=1 solid hookable wall, kind=3 unhookable wall, kind=9 freeze. "
		"The local controller rechecks all suggestions; do not issue frame-level button presses."); Writer.EndObject();
	Writer.BeginObject(); Writer.WriteAttribute("role"); Writer.WriteStrValue("user");
	Writer.WriteAttribute("content"); Writer.WriteStrValue(Observation.c_str()); Writer.EndObject();
	Writer.EndArray(); Writer.EndObject();
	return Writer.GetOutputString();
}
struct SChatState
{
	std::shared_ptr<CHttpRequest> m_pRequest;
	int m_Id = -1, m_LastWorldTick = -1;
	int64_t m_Sent = 0, m_NextRequest = 0, m_AdviceUntil = 0;
	char m_aUrl[512]{}, m_aModel[128]{};
	SChatAdvice m_Advice;
};
inline std::array<SChatState, 64> g_ChatStates;
inline int64_t g_NextChatRequest = 0;

// Slow language-model calls provide tactics. The game never waits for HTTP.
// Rate limit across all dummies: two submissions/sec, each dummy at most once/3sec.
inline bool ChatTactics(IHttp *pHttp, CGameWorld &World, int Id, int Slot,
	const bool *pOwn, int &Target, vec2 &Waypoint)
{
	if(Slot < 0 || Slot >= int(g_ChatStates.size()) || !pHttp || !World.GetCharacterById(Id)) return false;
	auto &State = g_ChatStates[Slot];
	const int64_t Now = time_get(), Freq = time_freq();
	const char *pUrl = g_MioBots.m_aApiUrl[0] ? g_MioBots.m_aApiUrl : DEFAULT_CHAT_URL;
	const bool Local = str_startswith(pUrl, "http://127.0.0.1:") || str_startswith(pUrl, "http://localhost:") || str_startswith(pUrl, "http://[::1]:");
	if(!g_MioBots.m_ApiEnabled || !g_UseChatApi || !g_MioBots.m_aApiToken[0] || !g_aChatModel[0] ||
		(!Local && !str_startswith(pUrl, "https://")))
	{
		if(State.m_pRequest) State.m_pRequest->Abort();
		State = {};
		g_ApiDiagnostics.m_Status = !g_MioBots.m_ApiEnabled ? EApiStatus::IDLE :
			!g_MioBots.m_aApiToken[0] ? EApiStatus::MISSING_KEY : !g_aChatModel[0] ? EApiStatus::MISSING_MODEL : EApiStatus::INVALID_URL;
		return false;
	}
	if(State.m_Id != Id || World.m_GameTick < State.m_LastWorldTick ||
		str_comp(State.m_aUrl, pUrl) || str_comp(State.m_aModel, g_aChatModel))
	{
		if(State.m_pRequest) State.m_pRequest->Abort();
		State = {}; State.m_Id = Id;
		str_copy(State.m_aUrl, pUrl); str_copy(State.m_aModel, g_aChatModel);
	}
	State.m_LastWorldTick = World.m_GameTick;
	if(State.m_pRequest && State.m_pRequest->Done())
	{
		auto &Request = State.m_pRequest;
		const bool Success = Request->State() == EHttpState::DONE;
		const int HttpStatus = Success ? Request->StatusCode() : 0;
		g_ApiDiagnostics.m_HttpStatus = HttpStatus;
		std::unique_ptr<json_value, decltype(&json_value_free)> Json(
			Success ? Request->ResultJson() : nullptr, json_value_free);
		const json_value *pError = Json ? &(*Json)["error"] : nullptr;
		const bool ApiError = pError && pError->type != json_none && pError->type != json_null;
		SetApiError("");
		if(!Success) SetApiError(TransportError(Request->Error()));
		else if(ApiError && (*pError)["message"].type == json_string)
			SetApiError((*pError)["message"].u.string.ptr, g_MioBots.m_aApiToken);
		else if(HttpStatus != 200) SetApiError("Server returned an HTTP error without a JSON message");
		SChatAdvice Advice;
		if(Json && HttpStatus == 200 && !ApiError && Now - State.m_Sent <= CHAT_TIMEOUT_SECONDS * Freq && ParseChatAdvice(Json.get(), Advice))
		{
			State.m_Advice = Advice; State.m_AdviceUntil = Now + 5 * Freq;
			g_ApiDiagnostics.m_Status = EApiStatus::ACCEPTED; ++g_ApiDiagnostics.m_Accepted;
		}
		else
			g_ApiDiagnostics.m_Status = Success && HttpStatus == 200 && !ApiError ? EApiStatus::INVALID_ACTION : EApiStatus::HTTP_ERROR;
		if(HttpStatus == 429) State.m_NextRequest = Now + 15 * Freq;
		else if(!Success || HttpStatus != 200) State.m_NextRequest = Now + 3 * Freq;
		State.m_pRequest.reset();
	}
	if(State.m_pRequest && Now - State.m_Sent > CHAT_TIMEOUT_SECONDS * Freq)
	{
		State.m_pRequest->Abort(); State.m_pRequest.reset();
		State.m_NextRequest = Now + 3 * Freq;
		g_ApiDiagnostics.m_Status = EApiStatus::EXPIRED;
		SetApiError("Model did not respond within 30 seconds");
	}
	if(!State.m_pRequest && Now >= State.m_NextRequest && Now >= g_NextChatRequest)
	{
		const auto *pLocal = World.GetCharacterById(Id);
		const vec2 Origin = pLocal->Core()->m_Pos;
		char Buffer[512];
		str_format(Buffer, sizeof(Buffer), "{\"self\":%d,\"x\":%d,\"y\":%d,\"players\":[", Id, round_to_int(Origin.x), round_to_int(Origin.y));
		std::string Observation = Buffer;
		std::vector<std::pair<float, int>> Neighbors;
		for(int Other = 0; Other < MAX_CLIENTS; ++Other)
			if(auto *pChar = World.GetCharacterById(Other))
				if(distance(Origin, pChar->Core()->m_Pos) < 1600.f) Neighbors.emplace_back(distance(Origin, pChar->Core()->m_Pos), Other);
		std::sort(Neighbors.begin(), Neighbors.end());
		bool First = true;
		for(size_t i = 0; i < std::min(size_t(12), Neighbors.size()); ++i)
		{
			const int Other = Neighbors[i].second;
			const auto *pChar = World.GetCharacterById(Other); const auto *pCore = pChar->Core();
			str_format(Buffer, sizeof(Buffer), "%s{\"id\":%d,\"own\":%d,\"x\":%d,\"y\":%d,\"vx\":%d,\"vy\":%d,\"frozen\":%d}",
				First ? "" : ",", Other, int(pOwn[Other]), round_to_int(pCore->m_Pos.x), round_to_int(pCore->m_Pos.y),
				round_to_int(pCore->m_Vel.x), round_to_int(pCore->m_Vel.y), int(FreezePrediction::Frozen(*pChar)));
			Observation += Buffer; First = false;
		}
		Observation += "],\"map_points\":["; First = true;
		auto *pCol = World.Collision();
		// Ray samples expose ledges, walls and freeze without sending the entire map.
		for(int Ray = 0; Ray < 24; ++Ray)
		{
			const vec2 Dir = direction(Ray * 2.f * pi / 24.f);
			for(int Dist = 32; Dist <= 640; Dist += 32)
			{
				const vec2 Pos = Origin + Dir * float(Dist);
				if(Pos.x < 0 || Pos.y < 0 || Pos.x >= pCol->GetWidth() * 32.f || Pos.y >= pCol->GetHeight() * 32.f) break;
				const int Index = pCol->GetPureMapIndex(Pos);
				const int Tile = pCol->GetTileIndex(Index), Front = pCol->GetFrontTileIndex(Index);
				const bool Freeze = FreezePrediction::At(World, Id, Pos);
				if(!Freeze && Tile != TILE_SOLID && Tile != TILE_NOHOOK && Front != TILE_SOLID && Front != TILE_NOHOOK) continue;
				str_format(Buffer, sizeof(Buffer), "%s[%d,%d,%d]", First ? "" : ",", round_to_int(Pos.x), round_to_int(Pos.y), Freeze ? 9 : (Tile == TILE_NOHOOK || Front == TILE_NOHOOK) ? 3 : 1);
				Observation += Buffer; First = false; break;
			}
		}
		Observation += "]}";
		const auto Body = ChatBody(g_aChatModel, Observation);
		std::shared_ptr<CHttpRequest> Request = HttpPostJson(pUrl, Body.c_str());
		Request->Sensitive(); Request->LogProgress(HTTPLOG::NONE); Request->MaxResponseSize(16384);
		// HTTP errors still complete normally so their status can be displayed.
		// Transport errors/aborts remain distinct from EHttpState::DONE.
		Request->FailOnErrorStatus(false);
		Request->Timeout(CTimeout{5000, CHAT_TIMEOUT_SECONDS * 1000, 0, 0}); Request->Proxy(g_MioBots.m_aApiProxy);
		if(!str_find(g_MioBots.m_aApiToken, "\r") && !str_find(g_MioBots.m_aApiToken, "\n"))
			Request->HeaderString("Authorization", (std::string("Bearer ") + g_MioBots.m_aApiToken).c_str());
		State.m_Sent = Now; State.m_NextRequest = Now + 3 * Freq;
		g_NextChatRequest = Now + Freq / 2; State.m_pRequest = Request;
		if(g_ApiDiagnostics.m_Requests == 0) g_ApiDiagnostics.m_Status = EApiStatus::WAITING;
		++g_ApiDiagnostics.m_Requests; pHttp->Run(Request);
	}
	if(Now >= State.m_AdviceUntil) return false;
	const auto &Advice = State.m_Advice;
	if(Advice.m_Target >= 0 && !pOwn[Advice.m_Target])
		if(auto *pTarget = World.GetCharacterById(Advice.m_Target))
			if(!FreezePrediction::Frozen(*pTarget) && World.GetCharacterById(Id)->CanCollide(Advice.m_Target) &&
				distance(pTarget->Core()->m_Pos, World.GetCharacterById(Id)->Core()->m_Pos) < 1600.f)
				Target = Advice.m_Target;
	if(!Advice.m_HasWaypoint) return false;
	auto *pCol = World.Collision(); const vec2 Goal = Advice.m_Waypoint;
	if(Goal.x < 16 || Goal.y < 16 || Goal.x >= pCol->GetWidth() * 32.f - 16 || Goal.y >= pCol->GetHeight() * 32.f - 16 ||
		pCol->CheckPoint(Goal) || FreezePrediction::At(World, Id, Goal)) return false;
	Waypoint = Goal;
	return true;
}
}
#endif
