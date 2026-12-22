#include "mio_particle_occlusion.h"
#include "mio_render.h"
#include "mio_practice_bot.h"
#include "mio_particle_shape.h"

#include "bot_local_only.h"
#include "mio_bots.h"

#include <base/math.h>

#include <engine/client.h>
#include <engine/demo.h>
#include <engine/keys.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/sound.h>

#include <generated/client_data.h>
#include <game/client/animstate.h>
#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <climits>
#include <cmath>

namespace
{
	struct SInputProbe
	{
		int m_Conn = 0, m_Direction = 0, m_Jump = 0, m_Hook = 0, m_Fire = 0;
		int64_t m_Until = 0;
	} s_InputProbe;
	constexpr float STORM_DURATION = 1.05f;
	// Jump Circles effect duration is user configurable (ClickGUI slider, ms storage).
	float PortalDuration()
	{
		return std::clamp(g_MioBots.m_PortalDurationMs, 100, 20000) / 1000.0f;
	}
	const char *const ACCESSORY_PATHS[] = {"mio/crown.png", "mio/headphones.png", "mio/horns.png", "mio/wizard_hat.png", "mio/visor.png", "mio/wings.png"};
	ColorRGBA FxColor(unsigned Value, float Alpha = 1.0f) { return color_cast<ColorRGBA>(ColorHSLA(Value)).WithAlpha(Alpha); }
	float Hash(int X, int Y, int Salt = 0)
	{
		unsigned V = unsigned(X) * 374761393u + unsigned(Y) * 668265263u + unsigned(Salt) * 2246822519u;
		V = (V ^ (V >> 13)) * 1274126177u;
		return ((V ^ (V >> 16)) & 0xffffu) / 65535.0f;
	}
	// Continuous world-space density. Smooth lattice interpolation avoids hard
	// edges and visible particle silhouettes without allocating fog textures.
	float FogNoise(vec2 P)
	{
		const int X = int(std::floor(P.x)), Y = int(std::floor(P.y));
		const float Fx = P.x - X, Fy = P.y - Y;
		const float U = Fx * Fx * Fx * (Fx * (Fx * 6.f - 15.f) + 10.f);
		const float V = Fy * Fy * Fy * (Fy * (Fy * 6.f - 15.f) + 10.f);
		return mix(mix(Hash(X, Y, 71), Hash(X + 1, Y, 71), U),
			mix(Hash(X, Y + 1, 71), Hash(X + 1, Y + 1, 71), U), V);
	}
}

void CMioRender::OnInit()
{
	m_Hat = Graphics()->LoadTexture("mio/cosmetic_hat.png", IStorage::TYPE_ALL);
	m_Glasses = Graphics()->LoadTexture("mio/cosmetic_glasses.png", IStorage::TYPE_ALL);
	for(size_t i = 0; i < m_aAccessories.size(); ++i)
		m_aAccessories[i] = Graphics()->LoadTexture(ACCESSORY_PATHS[i], IStorage::TYPE_ALL);
	OnReset();
}
void CMioRender::OnShutdown()
{
	Graphics()->UnloadTexture(&m_Hat);
	Graphics()->UnloadTexture(&m_Glasses);
	for(auto &Texture : m_aAccessories)
		Graphics()->UnloadTexture(&Texture);
}
void CMioRender::OnReset()
{
    m_aPracticeBots = {};
    m_QueuedBotSpawns = 0;
    m_aVisualPoses = {};
    m_SoulHitGate.Reset();
	s_InputProbe = {};
	m_aPlayers = {};
	m_aPortals = {};
	m_aSouls = {};
	m_aLogouts = {};
	m_aLastCharacterTime.fill(-100);
	m_NextLogout = 0;
	m_NextPortal = m_NextSoul = 0;
	m_ScanAge = -1;
	m_Shake = m_Time = 0;
	m_LastTick = m_LastDummy = -1;
	m_HitEventCount = 0;
	m_LastHitTarget = -1;
	m_NumQueuedHits = 0;
	m_CursorInitialized = false;
	m_CursorTrailHead = m_CursorTrailCount = 0;
	m_pPracticeWorld.reset();
	m_pPracticeStart.reset();
	m_aPracticeIds = {{-1, -1}};
	g_Config.m_ClMioFastPractice = 0;
}
void CMioRender::OnConsoleInit()
{
    Console()->Register("fakeplayer", "s[action] ?i[value] ?i[id]", CFGFLAG_CLIENT, [](IConsole::IResult *r, void *data) {
        auto *p = static_cast<CMioRender *>(data);
        const char *Action = r->GetString(0);
        if(str_comp(Action, "spawn") == 0) { p->SpawnPracticeBot(r->NumArguments() > 1 ? r->GetInteger(1) : 0); return; }
        const int Value = r->NumArguments() > 1 ? r->GetInteger(1) : 0;
        int Index = r->NumArguments() > 2 ? r->GetInteger(2) - 1 : -1;
        if(Index < 0) for(int i = 0; i < int(p->m_aPracticeBots.size()); ++i) if(p->m_aPracticeBots[i].m_Id >= 0) Index = i;
        if(Index < 0 || Index >= int(p->m_aPracticeBots.size()) || !p->PracticeActive()) { p->GameClient()->Echo("Spawn a practice tee first: :fakeplayer spawn"); return; }
        auto &Bot = p->m_aPracticeBots[Index];
        if(str_comp(Action, "remove") == 0) { if(auto *c = p->m_pPracticeWorld->GetCharacterById(Bot.m_Id)) c->Destroy(); Bot = {}; }
        else if(str_comp(Action, "attack") == 0) Bot.m_Attack = std::clamp(Value, -1, NUM_WEAPONS - 1);
        else if(str_comp(Action, "fight") == 0) Bot.m_Attack = Value ? WEAPON_HAMMER : -1;
        else if(str_comp(Action, "move") == 0) Bot.m_Motion = std::clamp(Value, -1, 1);
        else if(str_comp(Action, "hook") == 0) Bot.m_Hook = Value != 0;
        else if(str_comp(Action, "jump") == 0) Bot.m_Jump = Value != 0;
        else { p->GameClient()->Echo("fakeplayer: spawn [move], attack [-1=off,0=hammer,1=gun,2=shotgun,3=grenade,4=laser], move [-1/0/1], hook [0/1], jump [0/1], remove; optional final id"); return; }
        p->GameClient()->Echo("Practice tee updated locally.");
    }, this, "Local playground: spawn, attack, move, hook, jump, remove; optional value and 1-based bot id");

	Console()->Register("mio_test_aim", "i[x] i[y]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
		auto *p = static_cast<CMioRender *>(pData);
		if(!BotLocalOnly::Allowed(p->Client())) return;
		const int Conn = g_Config.m_ClDummy;
		vec2 Aim(pResult->GetInteger(0), pResult->GetInteger(1));
		if(length(Aim) < 1.f) Aim = vec2(1, 0);
		p->GameClient()->m_Controls.m_aMousePos[Conn] = Aim;
		auto &Input = p->GameClient()->m_Controls.m_aInputData[Conn];
		Input.m_TargetX = round_to_int(Aim.x); Input.m_TargetY = round_to_int(Aim.y); }, this, "Set raw aim for native hook-input diagnostics");
	Console()->Register("mio_test_input", "i[direction] i[jump] i[hook] i[fire] i[milliseconds]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
		auto *p=static_cast<CMioRender *>(pData);
		if(!BotLocalOnly::Allowed(p->Client())) return;
		s_InputProbe={g_Config.m_ClDummy,std::clamp(pResult->GetInteger(0),-1,1),pResult->GetInteger(1)!=0,pResult->GetInteger(2)!=0,pResult->GetInteger(3)!=0,time_get()+int64_t(std::clamp(pResult->GetInteger(4),0,2000))*time_freq()/1000}; }, this, "Local/LAN native input probe, automatically released within 2 seconds");
	Console()->Register("mio_practice", "?i[enable]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) {
		auto *p=static_cast<CMioRender *>(pData); p->SetPractice(pResult->NumArguments()?pResult->GetInteger(0)!=0:!p->PracticeActive()); }, this, "Enter/leave a detached local practice world");
	Console()->Register("mio_practice_restart", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) { static_cast<CMioRender *>(pData)->RestartPractice(); }, this, "Reset the local practice world to the saved entry position");
	Console()->Register("mio_practice_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
		auto *p=static_cast<CMioRender *>(pData); char Text[160]; vec2 Pos(0,0);
		if(p->PracticeActive()) if(auto *pChar=p->m_pPracticeWorld->GetCharacterById(p->GameClient()->m_aLocalIds[g_Config.m_ClDummy])) Pos=pChar->Core()->m_Pos;
		const auto *pServer=p->GameClient()->m_Snap.m_pLocalCharacter;
		str_format(Text,sizeof(Text),"active=%d local=%.1f,%.1f server=%d,%d tick=%d speed=%d",p->PracticeActive(),Pos.x,Pos.y,pServer?pServer->m_X:0,pServer?pServer->m_Y:0,p->PracticeActive()?p->m_pPracticeWorld->GameTick():0,g_Config.m_ClMioTimer?g_Config.m_ClMioTimerSpeed:100);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD,"mio/practice",Text); }, this, "Report the isolated and authoritative tee positions");
	Console()->Register("mio_portal_preview", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
		auto *p=static_cast<CMioRender *>(pData); const int Id=p->GameClient()->m_Snap.m_LocalClientId;
		if(!g_Config.m_ClMioJumpCircles || Id<0 || Id>=MAX_CLIENTS) return;
		auto &Portal=p->m_aPortals[p->m_NextPortal++ % p->m_aPortals.size()]; Portal.m_Pos=p->GameClient()->m_aClients[Id].m_RenderPos+vec2(0,22); Portal.m_Age=0; Portal.m_Alpha=1; }, this, "Preview one jump portal at the local tee");
	Console()->Register("mio_world_scan", "", CFGFLAG_CLIENT, ConScan, this, "Launch a world-space scan from the local tee (bindable)");
	Console()->Register("mio_storm_preview", "", CFGFLAG_CLIENT, ConStormPreview, this, "Preview the selected freeze lightning on the local tee");
	Console()->Register("mio_backdrop_test", "i[mode]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) { static_cast<CMioRender *>(pData)->m_BackdropTest = std::clamp(pResult->GetInteger(0), 0, 5); }, this, "Backdrop diagnostic: 0 off, 1 reference, 2 glass, 3 blur, 4 portal without refraction, 5 refracted portal");
	Console()->Register("mio_render_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
  auto *p = static_cast<CMioRender *>(pData);
  int Portals = 0, Souls = 0;
  for(const auto &P : p->m_aPortals) Portals += P.m_Age >= 0;
  for(const auto &S : p->m_aSouls) Souls += S.m_Age >= 0;
  char aBuf[256];
  str_format(aBuf, sizeof(aBuf), "world legacy-master=%d shaders=%d portals=%d souls=%d scan=%.2f shake=%.2f frame-ms=%.2f", g_Config.m_ClMioRender, p->Graphics()->IsWorldEffectsShaderSupported(), Portals, Souls, p->m_ScanAge, p->m_Shake, p->Client()->RenderFrameTime() * 1000.f);
  p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", aBuf);
		str_format(aBuf, sizeof(aBuf), "hit enabled=%d events=%d last-target=%d", g_Config.m_ClMioTargetHit, p->m_HitEventCount, p->m_LastHitTarget);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", aBuf);
		str_format(aBuf, sizeof(aBuf), "storm enabled=%d style=%d size=%d opacity=%d sparks=%d (automatic trigger configured by cl_mio_storm_trigger)", g_Config.m_ClMioFreezeStorm, g_Config.m_ClMioStormStyle, g_Config.m_ClMioStormSize, g_Config.m_ClMioStormAlpha, g_Config.m_ClMioStormSparks);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", aBuf);
		for(int i = 0; i < MAX_CLIENTS; ++i)
			if(p->GameClient()->m_Snap.m_aCharacters[i].m_Active)
			{
				str_format(aBuf, sizeof(aBuf), "tee=%d initialized=%d jumped=%d snap-jumped=%d deep-frozen=%d freeze-end=%d live=%d hit=%.2f storm=%.2f strikes=%d extended=%d", i, p->m_aPlayers[i].m_Initialized, p->m_aPlayers[i].m_Jumped, p->GameClient()->m_Snap.m_aCharacters[i].m_Cur.m_Jumped, p->GameClient()->m_aClients[i].m_DeepFrozen, p->GameClient()->m_aClients[i].m_FreezeEnd, p->GameClient()->m_aClients[i].m_LiveFrozen, p->m_aPlayers[i].m_Hit, p->m_aPlayers[i].m_Storm, p->m_aPlayers[i].m_Strikes, p->GameClient()->m_Snap.m_aCharacters[i].m_HasExtendedData);
				p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", aBuf);
			} }, this, "Report active local render effects for diagnostics");
}
void CMioRender::ConScan(IConsole::IResult *, void *pUserData)
{
	auto *pSelf = static_cast<CMioRender *>(pUserData);
	const int Id = pSelf->GameClient()->m_Snap.m_LocalClientId;
	if(Id >= 0 && Id < MAX_CLIENTS && pSelf->GameClient()->m_Snap.m_aCharacters[Id].m_Active)
		pSelf->Scan(pSelf->GameClient()->m_aClients[Id].m_RenderPos);
}
void CMioRender::ConStormPreview(IConsole::IResult *, void *pUserData)
{
	auto *pSelf = static_cast<CMioRender *>(pUserData);
	if(!g_Config.m_ClMioFreezeStorm)
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", "Enable Freeze storm to preview lightning");
		return;
	}
	const int Id = pSelf->GameClient()->m_Snap.m_LocalClientId;
	if(Id < 0 || Id >= MAX_CLIENTS || !pSelf->GameClient()->m_Snap.m_aCharacters[Id].m_Active)
	{
		pSelf->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/render", "Storm preview requires an active local tee");
		return;
	}
	pSelf->StartStorm(Id, pSelf->GameClient()->m_aClients[Id].m_RenderPos);
}
void CMioRender::StartStorm(int Id, vec2 Pos)
{
	auto &P = m_aPlayers[Id];
	P.m_Storm = STORM_DURATION;
	P.m_StormPos = Pos;
	P.m_Strikes = (P.m_Strikes + 1) % 1000000;
	if(Id == GameClient()->m_Snap.m_LocalClientId)
		m_Shake = 1;
}
void CMioRender::Scan(vec2 Pos)
{
	if(!g_Config.m_ClMioWorldScan)
		return;
	m_ScanPos = Pos;
	m_ScanAge = 0;
}
void CMioRender::Update()
{
	if(s_InputProbe.m_Until)
	{
		auto &Controls = GameClient()->m_Controls;
		const int Conn = s_InputProbe.m_Conn;
		const bool Held = time_get() < s_InputProbe.m_Until;
		Controls.m_aInputDirectionLeft[Conn] = Held && s_InputProbe.m_Direction < 0;
		Controls.m_aInputDirectionRight[Conn] = Held && s_InputProbe.m_Direction > 0;
		auto &Input = Controls.m_aInputData[Conn];
		Input.m_Direction = Held ? s_InputProbe.m_Direction : 0;
		Input.m_Jump = Held && s_InputProbe.m_Jump;
		Input.m_Hook = Held && s_InputProbe.m_Hook;
		if((Input.m_Fire & 1) != (Held && s_InputProbe.m_Fire))
			Input.m_Fire = (Input.m_Fire + 1) & INPUT_STATE_MASK;
		if(!Held)
			s_InputProbe = {};
	}
	UpdatePractice();
	if(Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK)
	{
		OnReset();
		return;
	}
	const int Tick = Client()->GameTick(g_Config.m_ClDummy);
	if(m_LastDummy != g_Config.m_ClDummy || (m_LastTick >= 0 && Tick < m_LastTick))
	{
		if(PracticeActive())
		{
			m_aPlayers = {};
			m_aPortals = {};
			m_CursorInitialized = false;
			m_CursorTrailHead = m_CursorTrailCount = 0;
		}
		else
			OnReset();
	}
	m_LastTick = Tick;
	m_LastDummy = g_Config.m_ClDummy;
	float Dt = std::clamp(Client()->RenderFrameTime(), 0.0f, 0.1f);
	if(Client()->State() == IClient::STATE_DEMOPLAYBACK)
	{
		const auto *pDemo = DemoPlayer()->BaseInfo();
		Dt *= pDemo->m_Paused ? 0.0f : pDemo->m_Speed;
	}
    if(g_Config.m_ClMioTimer && Client()->State() == IClient::STATE_ONLINE) Dt *= g_Config.m_ClMioTimerSpeed / 100.f;
	m_Time += Dt;
	m_Shake = g_Config.m_ClMioFreezeStorm ? std::max(0.0f, m_Shake - Dt * 2.8f) : 0.0f;
	if(!g_Config.m_ClMioWorldScan)
		m_ScanAge = -1;
	if(!g_Config.m_ClMioTargetHit && !(g_Config.m_ClMioSoulOnHit && MioPremiumFeature(g_Config.m_ClMioDeathSoul)))
		m_NumQueuedHits = 0;
	for(auto &P : m_aPortals)
		if(P.m_Age >= 0)
		{
			P.m_Age += Dt;
			if(!g_Config.m_ClMioJumpCircles || P.m_Age >= PortalDuration())
				P.m_Age = -1;
		}
	if(m_ScanAge >= 0)
	{
		m_ScanAge += Dt;
		if(m_ScanAge >= 2.5f)
			m_ScanAge = -1;
	}
	for(int i = 0; i < MAX_CLIENTS; ++i)
	{
		auto &P = m_aPlayers[i];
		P.m_Storm = g_Config.m_ClMioFreezeStorm ? std::max(0.0f, P.m_Storm - Dt) : 0.0f;
		P.m_Hit = g_Config.m_ClMioTargetHit ? std::max(0.0f, P.m_Hit - Dt) : 0.0f;
		const auto &Character = GameClient()->m_Snap.m_aCharacters[i];
		if(!Character.m_Active || !PracticeVisible(i))
		{
			P = {};
			continue;
		}
		if(MioPremiumFeature(g_Config.m_ClMioLogoutSpots))
		{
			m_aLastCharacterTime[i] = m_Time;
			m_aLastCharacterPos[i] = GameClient()->m_aClients[i].m_RenderPos;
		}
		// Freeze collision queries are only needed by these two enabled effects.
		if(!g_Config.m_ClMioFreezeStorm && !(g_Config.m_ClMioWorldScan && g_Config.m_ClMioScanOnFreeze))
		{
			P.m_Storm = 0;
			P.m_StormEnabled = P.m_ScanEnabled = false;
			continue;
		}
		// Observe server state independently of tee visibility, skin and render passes.
		const auto &Data = GameClient()->m_aClients[i];
		bool DeepFrozen = (Character.m_HasExtendedData && Character.m_ExtendedData.m_FreezeEnd == -1) || Data.m_DeepFrozen;
		const bool TimedFrozen = Character.m_HasExtendedData && Character.m_ExtendedData.m_FreezeEnd > Tick;
		// React on the first rendered frame with a replicated or locally
		// predicted freeze. Remote players always use authoritative snapshots.
		bool AnyFrozen = DeepFrozen || TimedFrozen || Data.m_LiveFrozen;
		if(i == GameClient()->m_Snap.m_LocalClientId)
			if(const auto *pChar = GameClient()->m_RegularPredictedWorld.GetCharacterById(i))
				AnyFrozen |= FreezePrediction::Frozen(*pChar) || FreezePrediction::At(GameClient()->m_RegularPredictedWorld, i, pChar->Core()->m_Pos);
		if(PracticeActive() && PracticeVisible(i))
			if(auto *pChar = m_pPracticeWorld->GetCharacterById(i))
			{
				DeepFrozen = pChar->Core()->m_DeepFrozen;
				AnyFrozen = FreezePrediction::Frozen(*pChar) || FreezePrediction::At(*m_pPracticeWorld, i, pChar->Core()->m_Pos);
			}
		const bool ScanEnabled = g_Config.m_ClMioWorldScan && g_Config.m_ClMioScanOnFreeze;
		if(i == GameClient()->m_Snap.m_LocalClientId && ScanEnabled && AnyFrozen && (!P.m_WasFrozen || !P.m_ScanEnabled))
			Scan(Data.m_RenderPos);
		P.m_WasFrozen = AnyFrozen;
		P.m_ScanEnabled = ScanEnabled;
		const bool TriggerFrozen = DeepFrozen || (g_Config.m_ClMioStormTrigger == 1 && AnyFrozen);
		const bool Enabled = g_Config.m_ClMioFreezeStorm && (!g_Config.m_ClMioStormSelf || i == GameClient()->m_Snap.m_LocalClientId);
		if(Enabled && TriggerFrozen && (!P.m_DeepFrozen || !P.m_StormEnabled))
			StartStorm(i, GameClient()->m_aClients[i].m_RenderPos);
		P.m_DeepFrozen = TriggerFrozen;
		P.m_StormEnabled = Enabled;
	}
	for(int Event = 0; Event < m_NumQueuedHits; ++Event)
	{
		const auto Hit=m_aQueuedHits[Event];
        const vec2 Pos=Hit.m_Pos;
		int Best = -1;
		float Dist = 64;
		for(int i = 0; i < MAX_CLIENTS; ++i)
		{
            if(!PracticeVisible(i)) continue;
            CNetObj_Character C{},Prev{};
            if(PracticeActive())
            {
                auto *pChar=m_pPracticeWorld->GetCharacterById(i);
                if(!pChar) continue;
                pChar->Core()->Write(&C); Prev=C;
            }
            else
            {
                if(!GameClient()->m_Snap.m_aCharacters[i].m_Active) continue;
                C=GameClient()->m_Snap.m_aCharacters[i].m_Cur;
                Prev=GameClient()->m_Snap.m_aCharacters[i].m_Prev;
            }
			// Hammer impulses can move the tee before the event reaches the render frame.
            const vec2 Display=PracticeActive()?vec2(C.m_X,C.m_Y):GameClient()->m_aClients[i].m_RenderPos;
            const float D=std::min({distance(Pos,vec2(C.m_X,C.m_Y)),distance(Pos,vec2(Prev.m_X,Prev.m_Y))+4.f,distance(Pos,Display)});
			if(D < Dist)
			{
				Best = i;
				Dist = D;
			}
		}
		// Resolve the actual victim before excluding our tee: an incoming hit
		// must not be reassigned to a nearby attacker.
        const bool OwnTarget=Best==GameClient()->m_aLocalIds[g_Config.m_ClDummy];
		m_LastHitTarget = OwnTarget?-1:Best;
		if(Best >= 0) {
            if(!OwnTarget && (!g_Config.m_ClMioTargetOwnHits || IsOwnHit(Best))) m_aPlayers[Best].m_Hit = 1.6f;
            if(g_Config.m_ClMioSoulOnHit && (!g_Config.m_ClMioSoulOwnHits || IsOwnHit(Best))) {
                vec2 HitPos=GameClient()->m_aClients[Best].m_RenderPos;
                if(PracticeActive()) if(auto *pChar=m_pPracticeWorld->GetCharacterById(Best)) HitPos=pChar->Core()->m_Pos;
                if(m_SoulHitGate.Claim(Best,Hit.m_Tick)) SpawnSoul(HitPos,Best,1.f);
            }
        }
	}
	m_NumQueuedHits = 0;
	// Souls also expire while menus are open or this component is disabled.
	for(auto &S : m_aSouls)
		if(S.m_Age >= 0)
		{
			S.m_Age += Dt;
			if(!MioPremiumFeature(g_Config.m_ClMioDeathSoul) || S.m_Age >= g_Config.m_ClMioSoulDuration / 1000.f)
			{
				S.m_Age = -1;
				S.m_pSkin.reset();
                S.m_Pose.m_pSkin.reset();
			}
		}
	if(!g_Config.m_ClMioCursorBlur)
		m_CursorInitialized = false;
	m_CursorTrailHead = m_CursorTrailCount = 0;
}
vec2 CMioRender::CameraShake() const
{
	if(!g_Config.m_ClMioFreezeStorm || GameClient()->m_Menus.IsActive())
		return vec2(0, 0);
	const float A = m_Shake * m_Shake * g_Config.m_ClMioStormShake / 100.0f * GameClient()->m_Camera.m_Zoom * 14.f;
	return vec2(std::sin(m_Time * 83), std::cos(m_Time * 67)) * A;
}
void CMioRender::ObservePlayer(int Id, vec2 Pos, int Jumped, float Alpha)
{
	if(Id < 0 || Id >= MAX_CLIENTS || (!g_Config.m_ClMioJumpCircles && !(g_Config.m_ClMioWorldScan && g_Config.m_ClMioScanOnJump)))
		return;
	auto &P = m_aPlayers[Id];
	if(P.m_Initialized)
	{
		if((Jumped & ~P.m_Jumped & 3) != 0)
		{
			if(g_Config.m_ClMioJumpCircles && (!g_Config.m_ClMioJumpSelf || Id == GameClient()->m_Snap.m_LocalClientId))
			{
				auto &Portal = m_aPortals[m_NextPortal];
				m_NextPortal = (m_NextPortal + 1) % m_aPortals.size();
				Portal.m_Pos = Pos + vec2(0, 22);
				Portal.m_Age = 0;
				Portal.m_Alpha = Alpha;
			}
			if(Id == GameClient()->m_Snap.m_LocalClientId && g_Config.m_ClMioScanOnJump)
				Scan(Pos);
		}
	}
	P.m_Initialized = true;
	P.m_Jumped = Jumped;
}
bool CMioRender::IsOwnHit(int Victim) const
{
    if(Victim < 0 || Victim >= MAX_CLIENTS || Victim == GameClient()->m_Snap.m_LocalClientId)
        return false;
    // Hit events contain a position, not the attacker's id. Attribute to the
    // closest recent attack whose weapon reach and aim intersect the victim.
    const auto ReadCharacter=[&](int Id,CNetObj_Character &Out) {
        if(PracticeActive())
        {
            auto *pChar=m_pPracticeWorld->GetCharacterById(Id);
            if(!pChar) return false;
            pChar->Core()->Write(&Out); Out.m_Weapon=pChar->GetActiveWeapon(); Out.m_AttackTick=pChar->GetAttackTick();
            return true;
        }
        if(!GameClient()->m_Snap.m_aCharacters[Id].m_Active) return false;
        Out=GameClient()->m_Snap.m_aCharacters[Id].m_Cur; return true;
    };
    CNetObj_Character Target{};
    if(!ReadCharacter(Victim,Target)) return false;
    const vec2 HitPos(Target.m_X,Target.m_Y);
    const int Tick=PracticeActive()?m_pPracticeWorld->GameTick():Client()->GameTick(g_Config.m_ClDummy);
    int Attacker = -1;
    float Best = 1e9f;
    for(int Id = 0; Id < MAX_CLIENTS; ++Id)
    {
        if(Id==Victim) continue;
        CNetObj_Character Char{};
        if(!ReadCharacter(Id,Char)) continue;
        const int Age = Tick - Char.m_AttackTick;
        const bool Hammer = Char.m_Weapon == WEAPON_HAMMER;
        if(Char.m_AttackTick <= 0 || Age < 0 || Age > (Hammer ? 10 : SERVER_TICK_SPEED * 2)) continue;
        const vec2 Origin(Char.m_X, Char.m_Y), Delta = HitPos - Origin;
        const float Dist = length(Delta);
        const vec2 Aim = direction(Char.m_Angle / 256.f);
        const float Along = dot(Delta, Aim);
        const float Side = std::abs(Delta.x * Aim.y - Delta.y * Aim.x);
        if(Dist > (Hammer ? 100.f : 900.f) || Along < -16.f || Side > (Hammer ? 60.f : 48.f)) continue;
        if(GameClient()->Collision()->IntersectLine(Origin, HitPos, nullptr, nullptr)) continue;
        const float Score = Age * 8.f + Side + Dist * .1f;
        if(Score < Best) { Best = Score; Attacker = Id; }
    }
    return Attacker >= 0 && Attacker == GameClient()->m_Snap.m_LocalClientId;
}
void CMioRender::Hit(vec2 Pos,bool Hammer)
{
	m_HitEventCount = (m_HitEventCount + 1) % 1000000;
	if(!g_Config.m_ClMioTargetHit && !(g_Config.m_ClMioSoulOnHit && MioPremiumFeature(g_Config.m_ClMioDeathSoul)))
		return;
	// DDNet processes events while m_Snap is cleared. Resolve after UpdatePositions.
	if(m_NumQueuedHits < (int)m_aQueuedHits.size())
		m_aQueuedHits[m_NumQueuedHits++] = {Pos,PracticeActive()?m_pPracticeWorld->GameTick():Client()->GameTick(g_Config.m_ClDummy),Hammer};
}
void CMioRender::Death(vec2 Pos, int Id, float Alpha)
{
    if(!g_Config.m_ClMioSoulSelf || Id == GameClient()->m_Snap.m_LocalClientId)
        SpawnSoul(Pos, Id, Alpha);
}
void CMioRender::SpawnSoul(vec2 Pos, int Id, float Alpha)
{
	if(!MioPremiumFeature(g_Config.m_ClMioDeathSoul) || Id < 0 || Id >= MAX_CLIENTS)
		return;
	auto &S = m_aSouls[m_NextSoul];
	m_NextSoul = (m_NextSoul + 1) % m_aSouls.size();
    const int SkinId=GameClient()->m_aClients[Id].m_Active?Id:GameClient()->m_Snap.m_LocalClientId;
    if(SkinId<0 || SkinId>=MAX_CLIENTS) return;
    const auto &Data=GameClient()->m_aClients[SkinId];
    const float HookLength=float(GameClient()->m_aTuning[g_Config.m_ClDummy].m_HookLength);
    S.m_Pose=MioHeaven::Freeze(m_aVisualPoses[Id],Pos,m_Time,Data.m_RenderInfo,direction(Data.m_RenderCur.m_Angle/256.f),HookLength);
    S.m_Pos = Pos;
    S.m_FlightDirection = g_Config.m_ClMioSoulFlight == 0 ? vec2(0, -1) : direction(-pi / 2.f + (random_float() - .5f) * pi * .8f);
	S.m_Age = 0;
	S.m_Alpha = Alpha;
	S.m_pSkin = Data.m_pSkinInfo;
	S.m_Info = Data.m_RenderInfo;
	S.m_Info.m_Size = 64;
	S.m_Info.m_TeeRenderFlags = 0;
	S.m_Info.m_ZzScale = vec2(1, 1);
	if(!PracticeActive() && GameClient()->IsOtherTeam(Id))
		S.m_Alpha *= g_Config.m_ClShowOthersAlpha / 100.0f;
}
void CMioRender::StylePlayer(int Id, CTeeRenderInfo &Info, float &Alpha) const
{
	if(g_Config.m_ClMioChams && (!g_Config.m_ClMioChamsSelf || Id == GameClient()->m_Snap.m_LocalClientId))
	{
		const ColorRGBA C = FxColor(g_Config.m_ClMioChamsColor);
		Info.m_CustomColoredSkin = true;
		Info.m_ColorBody = C;
		Info.m_ColorFeet = C;
		auto &Sixup = Info.m_aSixup[g_Config.m_ClDummy];
		for(int i = 0; i < protocol7::NUM_SKINPARTS; ++i)
		{
			Sixup.m_aUseCustomColors[i] = true;
			Sixup.m_aColors[i] = C;
		}
		Alpha *= g_Config.m_ClMioChamsAlpha / 100.0f;
	}
}
void CMioRender::Crystal(vec2 Pos, float Size, float Rot, ColorRGBA C)
{
	const vec2 Up = direction(Rot - pi / 2) * Size;
	const vec2 Side = direction(Rot) * Size * 0.52f;
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	IGraphics::CFreeformItem Left(Pos + Up, Pos, Pos - Side, Pos - Up);
	IGraphics::CFreeformItem Right(Pos + Up, Pos + Side, Pos, Pos - Up);
	Graphics()->SetColor(C);
	Graphics()->QuadsDrawFreeform(&Left, 1);
	Graphics()->SetColor(ColorRGBA(std::min(1.f, C.r + 0.25f), std::min(1.f, C.g + 0.25f), std::min(1.f, C.b + 0.25f), C.a));
	Graphics()->QuadsDrawFreeform(&Right, 1);
	Graphics()->QuadsEnd();
}
void CMioRender::Ring(vec2 Pos, float R, float Squash, ColorRGBA C, float Width)
{
	IGraphics::CFreeformItem aRing[64];
	for(int i = 0; i < 64; ++i)
	{
		const vec2 A = direction(i * 2 * pi / 64) * vec2(1, Squash);
		const vec2 B = direction((i + 1) * 2 * pi / 64) * vec2(1, Squash);
		aRing[i] = IGraphics::CFreeformItem(Pos + A * R, Pos + B * R, Pos + A * (R - Width), Pos + B * (R - Width));
	}
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	Graphics()->SetColor(C);
	Graphics()->QuadsDrawFreeform(aRing, 64);
	Graphics()->QuadsEnd();
}
void CMioRender::RenderStorm(int Id, const SPlayer &P, float Alpha)
{
	const float Age = STORM_DURATION - P.m_Storm;
	const float Scale = g_Config.m_ClMioStormSize / 100.f;
	const float Height = 420 * Scale;
	const float Fade = std::min(1.f, P.m_Storm * 4);
	const ColorRGBA C = FxColor(g_Config.m_ClMioStormColor, Fade * Alpha * g_Config.m_ClMioStormAlpha / 100.f);
	const int Seed = int(Age * 20) + P.m_Strikes * 31;
	const vec2 Pos = P.m_StormPos;
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	// All styles use plain world-space geometry, including legacy GL and GLES.
	const auto Segment = [&](vec2 From, vec2 To, float Width, ColorRGBA Color) {
		const vec2 Delta = To - From;
		if(length(Delta) < 0.01f)
			return;
		const vec2 Normal = normalize(vec2(-Delta.y, Delta.x));
		for(int Layer = 0; Layer < 3; ++Layer)
		{
			const float W = Width * (Layer == 0 ? 7.f : Layer == 1 ? 3.f :
										 1.f);
			Graphics()->SetColor(Layer == 2 ? ColorRGBA(1, 1, 1, Color.a) : Color.WithAlpha(Color.a * (Layer == 0 ? 0.08f : 0.24f)));
			IGraphics::CFreeformItem Q(From - Normal * W, To - Normal * W, From + Normal * W, To + Normal * W);
			Graphics()->QuadsDrawFreeform(&Q, 1);
		}
	};
	const int Style = g_Config.m_ClMioStormStyle;
	const int Paths = Style == 0 ? 1 : 2;
	for(int Path = 0; Path < Paths; ++Path)
	{
		vec2 Last = Pos + vec2(Style == 1 ? (Path ? 65.f : -65.f) * Scale : 0, -Height);
		for(int i = 1; i <= 20; ++i)
		{
			const float T = i / 20.f;
			float X = (Hash(Id + Path * MAX_CLIENTS, i, Seed) - 0.5f) * 75;
			if(Style == 1)
				X += (Path ? 65.f : -65.f) * (1 - T);
			else if(Style == 2)
				X = std::sin(T * pi * 5 + Age * 11 + Path * pi) * 65 * std::sin(T * pi) + X * 0.3f;
			const vec2 Next = Pos + vec2(i == 20 ? 0 : X * Scale, -Height * (1 - T));
			Segment(Last, Next, (Style == 0 ? 1.8f : 1.5f) * Scale, C);
			if(Style == 0 && i >= 4 && i <= 16 && i % 4 == 0)
			{
				vec2 Branch = Next;
				const float Side = i % 8 ? -1.f : 1.f;
				for(int j = 1; j <= 5; ++j)
				{
					const vec2 Tip = Next + vec2(Side * j * 21 + (Hash(Id, j + i * 5, Seed) - 0.5f) * 24, j * 16.f) * Scale;
					Segment(Branch, Tip, (1 - j / 7.f) * Scale, C.WithAlpha(C.a * (1 - j / 7.f)));
					Branch = Tip;
				}
			}
			Last = Next;
		}
	}
	// Deterministic ballistic sparks: bounded count, persistent trajectories and no allocations.
	for(int i = 0; i < g_Config.m_ClMioStormSparks; ++i)
	{
		const int Salt = P.m_Strikes * 17;
		const float T = Age - Hash(Id, i, Salt + 1) * 0.14f;
		const float Life = 0.55f + Hash(Id, i, Salt + 2) * 0.35f;
		if(T < 0 || T >= Life)
			continue;
		const vec2 Velocity = direction(-pi + Hash(Id, i, Salt + 3) * pi) * (100 + Hash(Id, i, Salt + 4) * 240) * Scale;
		const vec2 At = Pos + Velocity * T + vec2(0, 150 * Scale * T * T);
		const vec2 Tail = At - (Velocity + vec2(0, 300 * Scale * T)) * 0.025f;
		const float SparkFade = std::pow(1 - T / Life, 1.2f);
		Segment(Tail, At, (0.6f + Hash(Id, i, Salt + 5) * 0.5f) * Scale, C.WithAlpha(C.a * SparkFade));
	}
	Graphics()->QuadsEnd();
	Ring(Pos, (35 + Age * 105) * Scale, 0.3f, C.WithAlpha(C.a * std::max(0.f, 1 - Age)), 2.5f * Scale);
}
void CMioRender::RenderStorms(const float *V)
{
	if(!g_Config.m_ClMioFreezeStorm || g_Config.m_ClMioStormAlpha <= 0)
		return;
	const float Scale = g_Config.m_ClMioStormSize / 100.f;
	for(int Id = 0; Id < MAX_CLIENTS; ++Id)
	{
		const auto &P = m_aPlayers[Id];
		if(P.m_Storm <= 0 || !GameClient()->m_Snap.m_aCharacters[Id].m_Active)
			continue;
		// Cull the effect's full bounds, not just the tee's body.
		if(P.m_StormPos.x + 360 * Scale < V[0] || P.m_StormPos.x - 360 * Scale > V[2] ||
			P.m_StormPos.y + 150 * Scale < V[1] || P.m_StormPos.y - 420 * Scale > V[3])
			continue;
		const float Alpha = GameClient()->IsOtherTeam(Id) ? g_Config.m_ClShowOthersAlpha / 100.f : 1.f;
		RenderStorm(Id, P, Alpha);
	}
}
void CMioRender::RenderPlayerBack(int Id, vec2 Pos, float Alpha)
{
	if(Id < 0 || Id >= MAX_CLIENTS || g_Config.m_ClMioCosmetic != 9 ||
		(g_Config.m_ClMioCosmeticSelf && Id != GameClient()->m_Snap.m_LocalClientId) || !m_aAccessories[5].IsValid())
		return;
	const float Scale = g_Config.m_ClMioChams ? g_Config.m_ClMioChamsSize / 100.f : 1.f;
	const float Breath = std::sin(m_Time * 2.6f + Id * .3f);
	Graphics()->TextureSet(m_aAccessories[5]);
	Graphics()->QuadsBegin();
	Graphics()->QuadsSetRotation(0);
	Graphics()->SetColor(FxColor(g_Config.m_ClMioCosmeticColor, Alpha));
	IGraphics::CQuadItem Wings(Pos.x, Pos.y - 9.f * Scale, (120.f + Breath * 3.f) * Scale, (68.f + Breath) * Scale);
	Graphics()->QuadsDraw(&Wings, 1);
	Graphics()->QuadsEnd();
	Graphics()->SetColor(1, 1, 1, 1);
	Graphics()->TextureClear();
}

void CMioRender::RenderPlayer(int Id, vec2 Pos, vec2 Dir, float Alpha)
{
	if(Id < 0 || Id >= MAX_CLIENTS)
		return;
	const auto &P = m_aPlayers[Id];
	if(g_Config.m_ClMioTargetHit && P.m_Hit > 0)
	{
		const ColorRGBA C = FxColor(g_Config.m_ClMioHitColor, std::min(1.f, P.m_Hit * 3) * Alpha);
		for(int i = 0; i < 6; ++i)
		{
			const float A = m_Time * 3.2f + i * 2 * pi / 6;
			Crystal(Pos + vec2(std::cos(A) * 42, std::sin(A) * 20 - 7), 8, A * 0.3f, C);
		}
	}
	const int Mode = g_Config.m_ClMioCosmetic;
	if(Mode && (!g_Config.m_ClMioCosmeticSelf || Id == GameClient()->m_Snap.m_LocalClientId))
	{
		const float Bob = std::sin(m_Time * 3 + Id) * 1.2f;
		const float AccessoryScale = g_Config.m_ClMioChams ? g_Config.m_ClMioChamsSize / 100.f : 1.f;
		const auto Draw = [&](IGraphics::CTextureHandle Texture, vec2 At, float W, float H) {
			if(!Texture.IsValid())
				return;
			Graphics()->TextureSet(Texture);
			Graphics()->QuadsBegin();
			Graphics()->QuadsSetRotation(Dir.x * 0.035f);
			Graphics()->SetColor(FxColor(g_Config.m_ClMioCosmeticColor, Alpha));
			At = Pos + (At - Pos) * AccessoryScale;
			IGraphics::CQuadItem Q(At.x, At.y, W * AccessoryScale, H * AccessoryScale);
			Graphics()->QuadsDraw(&Q, 1);
			Graphics()->QuadsSetRotation(0);
			Graphics()->QuadsEnd();
		};
		if(Mode == 1 || Mode == 3)
			Draw(m_Hat, Pos + vec2(0, -33 + Bob), 52, 34);
		if(Mode == 2 || Mode == 3)
			Draw(m_Glasses, Pos + vec2(Dir.x * 5, -7), 34, 14);
		if(Mode >= 4 && Mode <= 8)
		{
			const bool Face = Mode == 8 || Mode == 5;
			Draw(m_aAccessories[Mode - 4], Pos + vec2(0, Face ? -7 : -35 + Bob), Face ? 54 : 62, Face ? 38 : 42);
		}
		if(Mode == 9)
		{
			// Wings are drawn before the tee by RenderPlayerBack.
			Ring(Pos + vec2(0, -45 * AccessoryScale + Bob), 19 * AccessoryScale, 0.25f, FxColor(g_Config.m_ClMioCosmeticColor, Alpha), 2.5f);
		}
	}
	Graphics()->SetColor(1, 1, 1, 1);
	Graphics()->TextureClear();
}
void CMioRender::RenderAtmosphere(const float *V, bool ParticlesOnly, bool FogOnly)
{
	if((!g_Config.m_ClMioParticles || g_Config.m_ClMioParticleCount == 0) &&
		(!g_Config.m_ClMioFog || g_Config.m_ClMioFogAlpha <= 0))
		return;
	int Step = 160;
	// Bound traversal even at the maximum allowed camera zoom.
	while(((V[2] - V[0]) / Step + 4) * ((V[3] - V[1]) / Step + 4) > 4096)
		Step *= 2;
	const int X0 = int(std::floor(V[0] / Step)) - 1, Y0 = int(std::floor(V[1] / Step)) - 1;
	const int X1 = int(std::ceil(V[2] / Step)) + 1, Y1 = int(std::ceil(V[3] / Step)) + 1;
    // Density depends on view dimensions, never on the camera-aligned cell count.
    const float VisibleCells = std::max(1.f, (V[2]-V[0])*(V[3]-V[1])/(Step*Step));
	const int Count = std::clamp(g_Config.m_ClMioParticleCount, 0, 500);
	int Budget = 0;
	Graphics()->TextureClear();
	Graphics()->QuadsBegin();
	if(!ParticlesOnly && g_Config.m_ClMioFog && g_Config.m_ClMioFogAlpha > 0)
	{
		// Shared vertex samples produce a continuous translucent mist layer.
		// The mesh stays bounded at extreme zoom; density remains world anchored.
		const float Cell = std::max(40.f, std::max((V[2] - V[0]) / 80.f, (V[3] - V[1]) / 48.f));
		const int Left = int(std::floor(V[0] / Cell)), Top = int(std::floor(V[1] / Cell));
		const int Right = int(std::ceil(V[2] / Cell)), Bottom = int(std::ceil(V[3] / Cell));
		const ColorRGBA Tint = FxColor(g_Config.m_ClMioFogColor);
		const auto ColorAt = [&](float X, float Y) {
			const vec2 P = vec2(X, Y) / 440.f + vec2(m_Time * .025f, -m_Time * .009f);
			const float Density = .60f * FogNoise(P) + .28f * FogNoise(P * 2.13f + vec2(17.f, 9.f)) + .12f * FogNoise(P * 4.37f);
			return Tint.WithAlpha(g_Config.m_ClMioFogAlpha / 100.f * (.10f + .72f * Density));
		};
		// Cache each lattice vertex once, including the common cell edges.
		std::vector<ColorRGBA> Colors((Right - Left + 1) * (Bottom - Top + 1));
		const int Stride = Right - Left + 1;
		for(int Y = Top; Y <= Bottom; ++Y)
			for(int X = Left; X <= Right; ++X)
				Colors[(Y - Top) * Stride + X - Left] = ColorAt(X * Cell, Y * Cell);
		for(int Y = Top; Y < Bottom; ++Y)
			for(int X = Left; X < Right; ++X)
			{
				const int I = (Y - Top) * Stride + X - Left;
				Graphics()->SetColor4(Colors[I], Colors[I + 1], Colors[I + Stride], Colors[I + Stride + 1]);
				IGraphics::CQuadItem Quad(X * Cell, Y * Cell, Cell, Cell);
				Graphics()->QuadsDrawTL(&Quad, 1);
			}
		Graphics()->SetColor(1, 1, 1, 1);
	}
    if(FogOnly || !g_Config.m_ClMioParticles || Count == 0)
    {
        Graphics()->QuadsEnd();
        Graphics()->SetColor(1,1,1,1);
        return;
    }
    const float Chaos=std::clamp(g_Config.m_ClMioParticleChaos/100.f,0.f,1.f);
	const float ParticleTime=m_Time*g_Config.m_ClMioParticleSpeed/100.f;
	for(int Y = Y0; Y <= Y1 && Budget < 800; ++Y)
		for(int X = X0; X <= X1 && Budget < 800; ++X)
		{
			if(FogOnly || !g_Config.m_ClMioParticles || Count == 0)
				continue;
			const float Density = Count / VisibleCells;
			const int N = int(Density) + (Hash(X, Y, 9) < Density - int(Density) ? 1 : 0);
			for(int i = 0; i < std::min(N, 20) && Budget < 800; ++i)
			{
				const float Phase = std::fmod(ParticleTime * (0.018f + Hash(X, Y, i + 40) * 0.02f) + Hash(X, Y, i + 20), 1.f);
                const float Seed=Hash(X,Y,100+i*31)*2.f*pi;
                const float Frequency=1.f+Chaos*(Hash(X,Y,101+i*31)*1.6f-.8f);
                const vec2 P(X*Step+Hash(X,Y,i+2)*Step+std::sin(ParticleTime*Frequency+i+Seed*Chaos)*(8+Chaos*Step*.3f),
                    (Y+1-Phase)*Step+Chaos*std::sin(ParticleTime*(.2f+Hash(X,Y,102+i*31)) + Seed)*Step*.13f);
                const float Size=g_Config.m_ClMioParticleSize*(1.f+Chaos*(Hash(X,Y,103+i*31)*1.4f-.6f));
                const float Spin=ParticleTime*(1.f+Chaos*(Hash(X,Y,104+i*31)*1.8f-.9f))+i+Seed*Chaos;
                const float Radius=Size;
                if(P.x+Radius<V[0] || P.x-Radius>V[2] || P.y+Radius<V[1] || P.y-Radius>V[3]) continue;
				const float A = std::sin(Phase * pi) * g_Config.m_ClMioParticleOpacity/100.f;
				const ColorRGBA C = FxColor(g_Config.m_ClMioParticleColor, A);
                ++Budget;
                Graphics()->SetColor(C);
                const auto Emit=[&](const IGraphics::CFreeformItem &Q){Graphics()->QuadsDrawFreeform(&Q,1);};
                const auto Occluded=[&](int Tx,int Ty) {
                    const int Index=Collision()->GetPureMapIndex(vec2(Tx*32.f+16,Ty*32.f+16));
                    return Index>=0 && (Collision()->GetTileIndex(Index)!=0 || Collision()->GetFrontTileIndex(Index)!=0);
                };
                MioParticleGeometry(P,Size,g_Config.m_ClMioParticleShape,Spin,[&](const IGraphics::CFreeformItem &Q) {
                    if(g_Config.m_ClMioParticleBehindTiles) MioParticleOcclusion::Submit(Q,Occluded,Emit);
                    else Emit(Q);
                });
			}
		}
	Graphics()->QuadsEnd();
	Graphics()->SetColor(1,1,1,1);
}
void CMioRender::RenderPortals()
{
	if(!g_Config.m_ClMioJumpCircles)
		return;
	bool Captured = false;
	float View[4];
	Graphics()->GetScreen(&View[0], &View[1], &View[2], &View[3]);
	for(const auto &P : m_aPortals)
	{
		if(P.m_Age < 0)
			continue;
		const float T = P.m_Age / PortalDuration(), R = 24 + (1 - std::pow(1 - T, 3.f)) * 66;
		if(P.m_Pos.x + R + 16 < View[0] || P.m_Pos.x - R - 16 > View[2] || P.m_Pos.y + R * .46f + 16 < View[1] || P.m_Pos.y - R * .46f - 16 > View[3])
			continue;
		const float Alpha = std::pow(1 - T, 1.2f) * P.m_Alpha;
		const ColorRGBA C = FxColor(g_Config.m_ClMioPortalColor, Alpha);
		if(Graphics()->IsBackdropSupported())
		{
			if(!Captured)
			{
				Graphics()->BackdropCapture(0, 0.0f);
				Captured = true;
			}
			IGraphics::SBackdropRect Rect;
			Rect.m_X = P.m_Pos.x - R;
			Rect.m_Y = P.m_Pos.y - R * 0.46f;
			Rect.m_W = R * 2;
			Rect.m_H = R * 0.92f;
			Rect.m_Rounding = Rect.m_H * 0.5f;
			Rect.m_Effect = 1;
			Rect.m_Opacity = Alpha;
			Rect.m_BlurMix = 0;
			Rect.m_Refraction = std::clamp(g_Config.m_ClMioPortalRefraction / 100.f, 0.0f, 3.0f);
			Rect.m_Chromatic = g_Config.m_ClMioPortalChromatic / 100.f;
			Rect.m_RimLight = 1;
			Rect.m_Tint = C.WithAlpha(0.12f);
			Rect.m_Time = m_Time;
			Graphics()->DrawBackdropRect(Rect);
		}
		Ring(P.m_Pos, R + 5, 0.46f, C.WithAlpha(Alpha * 0.25f), 12);
		Ring(P.m_Pos, R, 0.46f, C, 4.f);
		Ring(P.m_Pos, R * 0.8f, 0.46f, C.WithAlpha(Alpha * 0.7f), 2);
		// Spiral ribbons preserve the portal motion on the compatibility renderer.
		Graphics()->TextureClear();
		Graphics()->LinesBegin();
		for(int Arm = 0; Arm < 3; ++Arm)
		{
			IGraphics::CLineItem Ribbon[24];
			for(int Segment = 0; Segment < 24; ++Segment)
			{
				const float A = Segment / 24.f, B = (Segment + 1) / 24.f;
				const float Phase = m_Time * 2.8f + Arm * 2 * pi / 3;
				const vec2 From = P.m_Pos + direction(Phase + A * 4.5f) * vec2(R * A, R * A * .46f);
				const vec2 To = P.m_Pos + direction(Phase + B * 4.5f) * vec2(R * B, R * B * .46f);
				Ribbon[Segment] = IGraphics::CLineItem(From, To);
			}
			Graphics()->SetColor(C.WithAlpha(Alpha * .4f));
			Graphics()->LinesDraw(Ribbon, 24);
		}
		Graphics()->LinesEnd();
		for(int i = 0; i < 8; ++i)
		{
			const float A = m_Time * 2.5f + i * pi / 4;
			Crystal(P.m_Pos + direction(A) * vec2(R * 0.9f, R * 0.42f), 3.5f, A, C);
		}
	}
}
void CMioRender::RenderScan(const float *V)
{
	if(!g_Config.m_ClMioWorldScan || m_ScanAge < 0)
		return;
	const float R = m_ScanAge * 650, Fade = std::min(1.f, (2.5f - m_ScanAge) * 2);
	const ColorRGBA C = FxColor(g_Config.m_ClMioScanColor, Fade * 0.75f);
	// DDNet has an orthographic 2D world and no meaningful scene depth attachment.
	// Reconstruct world positions from the camera mapping, on each map surface tile.
	const int X0 = std::max(0, int(std::floor(std::max(V[0], m_ScanPos.x - R - 65) / 32))), Y0 = std::max(0, int(std::floor(std::max(V[1], m_ScanPos.y - R - 65) / 32)));
	const int X1 = std::min(GameClient()->Collision()->GetWidth() - 1, int(std::min(V[2], m_ScanPos.x + R + 65) / 32));
	const int Y1 = std::min(GameClient()->Collision()->GetHeight() - 1, int(std::min(V[3], m_ScanPos.y + R + 65) / 32));
	bool Capture = false;
	int Budget = 0;
	for(int Y = Y0; Y <= Y1 && Budget < 600; ++Y)
	{
		// Visit only this row's annulus, including on maps with empty interiors.
		const float Dy = Y * 32.f + 16 - m_ScanPos.y;
		const float OuterSquared = (R + 65) * (R + 65) - Dy * Dy;
		if(OuterSquared < 0)
			continue;
		const float Span = std::sqrt(OuterSquared);
		const int RowStart = std::max(X0, int(std::ceil((m_ScanPos.x - Span - 16) / 32)));
		const int RowEnd = std::min(X1, int(std::floor((m_ScanPos.x + Span - 16) / 32)));
		const float InnerSquared = R > 65 ? (R - 65) * (R - 65) - Dy * Dy : -1.f;
		const float InnerSpan = std::sqrt(std::max(0.f, InnerSquared));
		const int SkipStart = int(std::floor((m_ScanPos.x - InnerSpan - 16) / 32)) + 1;
		const int SkipEnd = int(std::ceil((m_ScanPos.x + InnerSpan - 16) / 32)) - 1;
		for(int X = RowStart; X <= RowEnd && Budget < 600; ++X)
		{
			if(InnerSquared > 0 && X >= SkipStart && X <= SkipEnd)
			{
				X = SkipEnd;
				continue;
			}
			const vec2 P(X * 32.f + 16, Y * 32.f + 16);
			if(std::abs(distance(P, m_ScanPos) - R) > 65)
				continue;
			const int Index = GameClient()->Collision()->GetPureMapIndex(P);
			if(!GameClient()->Collision()->GetTileIndex(Index) && !GameClient()->Collision()->GetFrontTileIndex(Index))
				continue;
			++Budget;
			if(Graphics()->IsWorldEffectsShaderSupported())
			{
				if(!Capture)
				{
					Graphics()->BackdropCapture(0, 0.0f);
					Capture = true;
				}
				IGraphics::SBackdropRect Rect;
				Rect.m_X = X * 32.f;
				Rect.m_Y = Y * 32.f;
				Rect.m_W = Rect.m_H = 32;
				Rect.m_Effect = 2;
				Rect.m_Tint = C;
				Rect.m_Opacity = Fade;
				Rect.m_EffectData = ColorRGBA(m_ScanPos.x, m_ScanPos.y, R, 48);
				Graphics()->DrawBackdropRect(Rect);
			}
			else
			{
				const float A = std::max(0.f, 1 - std::abs(distance(P, m_ScanPos) - R) / 48) * C.a;
				Graphics()->DrawRect(X * 32.f, Y * 32.f, 32, 32, C.WithAlpha(A * 0.18f), 0, 0);
				Graphics()->TextureClear();
				Graphics()->LinesBegin();
				Graphics()->SetColor(C.WithAlpha(A));
				IGraphics::CLineItem Lines[4] = {{X * 32.f, Y * 32.f, (X + 1) * 32.f, Y * 32.f}, {X * 32.f, Y * 32.f, X * 32.f, (Y + 1) * 32.f}, {P.x, Y * 32.f, P.x, (Y + 1) * 32.f}, {X * 32.f, P.y, (X + 1) * 32.f, P.y}};
				Graphics()->LinesDraw(Lines, 4);
				Graphics()->LinesEnd();
			}
		}
	}
	Ring(m_ScanPos, R, 1, C.WithAlpha(C.a * 0.4f), 2);
}
void CMioRender::RenderSouls(float)
{
	if(!MioPremiumFeature(g_Config.m_ClMioDeathSoul))
		return;
	for(auto &S : m_aSouls)
	{
		if(S.m_Age < 0)
			continue;
        const float T = std::clamp(S.m_Age / (g_Config.m_ClMioSoulDuration / 1000.f), 0.f, 1.f);
        const vec2 Offset = S.m_FlightDirection * (T * 170 + T * T * 75);
        const float Alpha = std::pow(1 - T, 1.4f) * g_Config.m_ClMioSoulOpacity / 100.f * S.m_Alpha;
        auto Pose = S.m_Pose;
        const auto Color = FxColor(g_Config.m_ClMioSoulColor);
        Pose.m_Info.m_CustomColoredSkin = true;
        Pose.m_Info.m_ColorBody = Pose.m_Info.m_ColorFeet = Color;
        for(auto &C : Pose.m_Info.m_aSixup[g_Config.m_ClDummy].m_aColors) C = Color;
        GameClient()->m_Players.RenderFrozenPose(Pose, Offset, Alpha);
	}
}
void CMioRender::RenderCursor(int Container, int Offset, vec2 Pos, float Scale, float Alpha)
{
	const bool Enabled = g_Config.m_ClMioCursorBlur && g_Config.m_ClMioCursorBlurStrength > 0 && !GameClient()->m_Menus.IsActive();
	const int Id = GameClient()->m_Snap.m_LocalClientId;
	const vec2 Origin = Id >= 0 && Id < MAX_CLIENTS && GameClient()->m_Snap.m_aCharacters[Id].m_Active ? GameClient()->m_aClients[Id].m_RenderPos : GameClient()->m_Camera.m_Center;
	const vec2 Target = Pos - Origin;
	const float Strength = g_Config.m_ClMioCursorBlurStrength / 100.f;
    if(!Enabled || !m_CursorInitialized || distance(Target, m_LastCursor) > 600)
    {
        m_LastCursor = Target;
        m_CursorTrailCount = m_CursorTrailHead = 0;
    }
    if(Enabled)
    {
        const float Dt = std::clamp(Client()->RenderFrameTime(), 0.f, .1f);
        m_LastCursor = mix(m_LastCursor, Target, 1.f - std::exp(-Dt * (90.f - Strength * 72.f)));
        const float Now = LocalTime(), Lifetime = g_Config.m_ClMioCursorTrail / 1000.f;
        const int Last = (m_CursorTrailHead + 127) % 128;
        if(!m_CursorTrailCount || Now - m_aCursorTrail[Last].m_Time >= .008f)
        {
            m_aCursorTrail[m_CursorTrailHead] = {m_LastCursor, Now};
            m_CursorTrailHead = (m_CursorTrailHead + 1) % 128;
            m_CursorTrailCount = std::min(m_CursorTrailCount + 1, 128);
        }
        for(int i = m_CursorTrailCount; i > 0; --i)
        {
            const auto &Sample = m_aCursorTrail[(m_CursorTrailHead - i + 128) % 128];
            const float Age = Now - Sample.m_Time;
            if(Age < 0.f || Age > Lifetime) continue;
            const float Fade = 1.f - Age / Lifetime;
            const vec2 Trail = Origin + Sample.m_Pos;
            Graphics()->SetColor(1, 1, 1, Alpha * Fade * Fade * .24f * Strength);
            Graphics()->RenderQuadContainerAsSprite(Container, Offset, Trail.x, Trail.y, Scale, Scale);
        }
    }
	m_CursorInitialized = Enabled;
	Pos = Origin + m_LastCursor;
	Graphics()->SetColor(1, 1, 1, Alpha);
	Graphics()->RenderQuadContainerAsSprite(Container, Offset, Pos.x, Pos.y, Scale, Scale);
}

void CMioRender::RenderParticlesBehindTiles()
{
    if(!g_Config.m_ClMioParticleBehindTiles || !g_Config.m_ClMioParticles || g_Config.m_ClMioParticleCount <= 0 ||
        (Client()->State()!=IClient::STATE_ONLINE && Client()->State()!=IClient::STATE_DEMOPLAYBACK)) return;
    float Saved[4],View[4];
    Graphics()->GetScreen(&Saved[0],&Saved[1],&Saved[2],&Saved[3]);
    const auto Center=GameClient()->m_Camera.m_Center;
    Graphics()->MapScreenToWorld(Center.x,Center.y,100,100,100,0,0,Graphics()->WorldAspect(),GameClient()->m_Camera.m_Zoom,View);
    Graphics()->MapScreen(View[0],View[1],View[2],View[3]);
    RenderAtmosphere(View,true,false);
    Graphics()->MapScreen(Saved[0],Saved[1],Saved[2],Saved[3]);
}

void CMioRender::OnRender()
{
	if((Client()->State() != IClient::STATE_ONLINE && Client()->State() != IClient::STATE_DEMOPLAYBACK))
		return;
	if(!PracticeActive() && !(g_Config.m_ClMioParticles && g_Config.m_ClMioParticleCount > 0) &&
		!(g_Config.m_ClMioFog && g_Config.m_ClMioFogAlpha > 0) && !g_Config.m_ClMioJumpCircles &&
		!g_Config.m_ClMioWorldScan && !MioPremiumFeature(g_Config.m_ClMioDeathSoul) && !MioPremiumFeature(g_Config.m_ClMioLogoutSpots) &&
		!g_Config.m_ClMioFreezeStorm)
		return;
	float Saved[4], View[4];
	Graphics()->GetScreen(&Saved[0], &Saved[1], &Saved[2], &Saved[3]);
	const vec2 Center = GameClient()->m_Camera.m_Center;
	Graphics()->MapScreenToWorld(Center.x, Center.y, 100, 100, 100, 0, 0, Graphics()->WorldAspect(), GameClient()->m_Camera.m_Zoom, View);
	Graphics()->MapScreen(View[0], View[1], View[2], View[3]);
    if(PracticeActive()) for(const auto &Bot : m_aPracticeBots) if(Bot.m_Id >= 0) {
        if(auto *c = m_pPracticeWorld->GetCharacterById(Bot.m_Id)) {
            CNetObj_Character Prev{}, Cur{};
            Bot.m_Previous.Write(&Prev); c->Core()->Write(&Cur);
            Prev.m_Weapon = Cur.m_Weapon = c->GetActiveWeapon();
            Prev.m_AttackTick = Cur.m_AttackTick = Client()->GameTick(g_Config.m_ClDummy) - (m_pPracticeWorld->GameTick() - c->GetAttackTick());
            const int Id = GameClient()->m_Snap.m_LocalClientId;
            if(Id >= 0) GameClient()->m_Players.RenderPracticeTee(Prev, Cur, GameClient()->m_aClients[Id].m_RenderInfo, PracticeIntraTick());
        }
    }
	RenderAtmosphere(View, false, g_Config.m_ClMioParticleBehindTiles != 0);
	RenderPortals();
	RenderScan(View);
	RenderSouls(0);
	RenderLogouts();
	// This component runs after foreground map layers, so freeze tiles cannot hide the bolt.
	RenderStorms(View);
	Graphics()->SetColor(1, 1, 1, 1);
	Graphics()->TextureClear();
	Graphics()->QuadsSetRotation(0);
	if(PracticeActive())
	{
		Graphics()->MapScreen(0, 0, Graphics()->ScreenWidth(), Graphics()->ScreenHeight());
		const char *Text = "LOCAL PRACTICE  /  mio_practice_restart  /  mio_practice 0 to return";
		const float Font = 12.f, W = TextRender()->TextWidth(Font, Text) + 24.f;
		const float X = (Graphics()->ScreenWidth() - W) * .5f;
		const float Y = Graphics()->ScreenHeight() * .14f;
		Graphics()->DrawRect(X, Y, W, 28, ColorRGBA(.07f, .035f, .12f, .82f), IGraphics::CORNER_ALL, 6);
		TextRender()->TextColor(ColorRGBA(.83f, .65f, 1, 1));
		TextRender()->Text(X + 12, Y + 8, Font, Text);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
	Graphics()->MapScreen(Saved[0], Saved[1], Saved[2], Saved[3]);
}

void CMioRender::RenderBackdropTest()
{
	if(!m_BackdropTest)
		return;
	float Old[4];
	Graphics()->GetScreen(&Old[0], &Old[1], &Old[2], &Old[3]);
	const float W = Graphics()->ScreenWidth(), H = Graphics()->ScreenHeight();
	Graphics()->MapScreen(0, 0, W, H);
	Graphics()->TextureClear();
	Graphics()->DrawRect(0, 0, W, H, ColorRGBA(.06f, .08f, .12f, 1), IGraphics::CORNER_NONE, 0);
	const ColorRGBA Colors[] = {ColorRGBA(.8f, .14f, .1f, 1), ColorRGBA(.1f, .65f, .2f, 1), ColorRGBA(.15f, .2f, .85f, 1), ColorRGBA(.8f, .65f, .1f, 1)};
	for(int y = 0; y < 4; ++y)
		for(int x = 0; x < 6; ++x)
		{
			const auto C = Colors[(x + y * 2) % 4];
			Graphics()->DrawRect(x * W / 6, y * H / 4, W / 6, H / 4, C, IGraphics::CORNER_NONE, 0);
		}
	for(int x = 0; x < int(W); x += 8)
		Graphics()->DrawRect(x, 0, 1, H, ColorRGBA(1, 1, 1, .22f), IGraphics::CORNER_NONE, 0);
	for(int y = 0; y < int(H); y += 8)
		Graphics()->DrawRect(0, y, W, 1, ColorRGBA(1, 1, 1, .22f), IGraphics::CORNER_NONE, 0);
	if(m_BackdropTest >= 2)
	{
		Graphics()->BackdropCapture(1, .8f);
		IGraphics::SBackdropRect Rect;
		Rect.m_X = m_BackdropTest == 3 ? 0 : W * .07f;
		Rect.m_Y = m_BackdropTest == 3 ? 0 : H * .19f;
		Rect.m_W = m_BackdropTest == 3 ? W : W * .61f;
		Rect.m_H = m_BackdropTest == 3 ? H : H * .56f;
		Rect.m_Opacity = 1;
		Rect.m_BlurMix = 1;
		Rect.m_Saturation = 1;
		Rect.m_Brightness = 1;
		Rect.m_Tint = ColorRGBA(0, 0, 0, 0);
		Rect.m_Refraction = 0;
		Rect.m_Chromatic = 0;
		Rect.m_RimLight = 0;
		Rect.m_BorderWidth = 0;
		if(m_BackdropTest >= 4)
		{
			Rect.m_Effect = 1;
			Rect.m_BlurMix = 0;
			Rect.m_Refraction = m_BackdropTest == 5 ? 1.f : 0.f;
			Rect.m_Chromatic = 0;
			Rect.m_Time = 2.25f;
			Rect.m_Tint = ColorRGBA(.5f, .2f, 1.f, 0);
		}
		Graphics()->DrawBackdropRect(Rect);
	}
	Graphics()->MapScreen(Old[0], Old[1], Old[2], Old[3]);
}

void CMioRender::Logout(int Id)
{
	if(Id < 0 || Id >= MAX_CLIENTS) return;
    if((g_Config.m_ClMioLogoutSelf && Id != GameClient()->m_Snap.m_LocalClientId) || !MioPremiumFeature(g_Config.m_ClMioLogoutSpots) || m_Time - m_aLastCharacterTime[Id] > .5f) { m_aVisualPoses[Id] = {}; return; }
	const auto &Client = GameClient()->m_aClients[Id];
	auto &Ghost = m_aLogouts[m_NextLogout++ % m_aLogouts.size()];
	Ghost.m_Pose = m_aVisualPoses[Id];
    Ghost.m_Pos = m_aLastCharacterPos[Id];
	Ghost.m_Info = Client.m_RenderInfo;
	Ghost.m_pSkin = Client.m_pSkinInfo;
	Ghost.m_Info.m_Size = 64;
	Ghost.m_Info.m_TeeRenderFlags = 0;
	Ghost.m_Expires = LocalTime() + g_Config.m_ClMioLogoutSeconds;
	str_copy(Ghost.m_aName, Client.m_aName);
    m_aVisualPoses[Id] = {};
}
void CMioRender::RenderLogouts()
{
	if(PracticeActive())
		return;
	for(auto &Ghost : m_aLogouts)
	{
		if(Ghost.m_Expires < 0)
			continue;
		if(!MioPremiumFeature(g_Config.m_ClMioLogoutSpots) || LocalTime() >= Ghost.m_Expires)
		{
			Ghost.m_Expires = -1;
			Ghost.m_pSkin.reset();
            Ghost.m_Pose.m_pSkin.reset();
			continue;
		}
		const float Alpha = .38f * std::min(1.f, (Ghost.m_Expires - LocalTime()) / 2.f);
		GameClient()->m_Players.RenderFrozenPose(Ghost.m_Pose, vec2(0, 0), Alpha);
		const float Font = 20.f;
		const float Width = TextRender()->TextWidth(Font, Ghost.m_aName);
		TextRender()->TextColor(ColorRGBA(.8f, .7f, 1.f, Alpha + .12f));
		TextRender()->Text(Ghost.m_Pos.x - Width / 2, Ghost.m_Pos.y - 45, Font, Ghost.m_aName);
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

void CMioRender::SetPractice(bool Enable)
{
	if(Enable == PracticeActive())
	{
		g_Config.m_ClMioFastPractice = Enable;
		return;
	}
	if(!Enable)
	{
		for(int Conn = 0; Conn < 2; ++Conn)
		{
			if(Conn == 1 && !Client()->DummyConnected())
				continue;
			auto Sent = m_aPracticeNeutral[Conn];
			if(const int *pSent = Client()->GetInput(INT_MAX, Conn ^ g_Config.m_ClDummy))
				mem_copy(&Sent, pSent, sizeof(Sent));
			auto &User = GameClient()->m_Controls.m_aInputData[Conn];
			User.m_Fire = (Sent.m_Fire + (User.m_Fire & 1)) & INPUT_STATE_MASK;
			User.m_NextWeapon = Sent.m_NextWeapon;
			User.m_PrevWeapon = Sent.m_PrevWeapon;
			User.m_WantedWeapon = 0;
			if(Conn != g_Config.m_ClDummy)
			{
				auto &Partner = GameClient()->m_DummyInput;
				Partner.m_Fire = Sent.m_Fire;
				Partner.m_NextWeapon = Sent.m_NextWeapon;
				Partner.m_PrevWeapon = Sent.m_PrevWeapon;
			}
		}
		GameClient()->m_Particles.OnReset();
		GameClient()->m_DamageInd.OnReset();
		GameClient()->m_Sounds.OnReset();
		GameClient()->m_PredictedWorld.m_PredictedEvents.clear();
		GameClient()->m_GameWorld.m_PredictedEvents.clear();
		m_pPracticeWorld.reset();
		m_pPracticeStart.reset();
        m_aPracticeBots = {};
    m_QueuedBotSpawns = 0;
		g_Config.m_ClMioFastPractice = 0;
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/practice", "Returned to the server tee. Local practice never teleports the authoritative player.");
		return;
	}
	if(Client()->State() != IClient::STATE_ONLINE || GameClient()->m_Tas.IsRunning())
	{
		g_Config.m_ClMioFastPractice = 0;
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/practice", "Join a map and stop TAS before entering practice.");
		return;
	}
	const int Id = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
	auto &Source = GameClient()->m_RegularPredictedWorld;
	if(Id < 0 || Id >= MAX_CLIENTS || !Source.Collision() || !Source.TuningList() || !GameClient()->m_Snap.m_pGameInfoObj || !Source.GetCharacterById(Id))
	{
		g_Config.m_ClMioFastPractice = 0;
		return;
	}
	m_pPracticeWorld = std::make_unique<CGameWorld>();
	m_pPracticeWorld->CopyWorldClean(&Source);
    std::copy_n(Source.TuningList(),m_aPracticeTuning.size(),m_aPracticeTuning.begin());
    for(auto &Tune:m_aPracticeTuning) { Tune.m_PlayerCollision=1; Tune.m_PlayerHooking=1; }
    m_pPracticeWorld->SetTuningList(m_aPracticeTuning.data());
    m_pPracticeWorld->m_WorldConfig.m_IsSolo = false;
    m_pPracticeWorld->m_WorldConfig.m_InfiniteAmmo = true;
    if(auto *Owner=m_pPracticeWorld->GetCharacterById(Id)) MioPractice::EnableInteraction(*Owner);
	m_pPracticeWorld->m_LocalClientId = Id;
	m_pPracticeWorld->m_WorldConfig.m_PredictWeapons = true;
	m_pPracticeWorld->m_WorldConfig.m_PredictTiles = true;
	m_pPracticeWorld->m_WorldConfig.m_PredictFreeze = true;
	m_pPracticeWorld->m_WorldConfig.m_PredictEvents = true;
	m_pPracticeWorld->m_WorldConfig.m_LocalEvents = true;
    m_pPracticeWorld->m_WorldConfig.m_MioClientPhysics = true;
	m_pPracticeWorld->m_PredictedEvents.clear();
	m_aPracticeIds = {{GameClient()->m_aLocalIds[0], Client()->DummyConnected() ? GameClient()->m_aLocalIds[1] : -1}};
	// Other players do not keep moving or colliding in this isolated dimension.
	for(int Other = 0; Other < MAX_CLIENTS; ++Other)
		if(Other != m_aPracticeIds[0] && Other != m_aPracticeIds[1])
			if(auto *pChar = m_pPracticeWorld->GetCharacterById(Other))
				pChar->Destroy();
	for(auto *pProj = static_cast<CProjectile *>(m_pPracticeWorld->FindFirst(CGameWorld::ENTTYPE_PROJECTILE)); pProj;)
	{
		auto *pNext = static_cast<CProjectile *>(pProj->NextEntity());
		if(pProj->GetOwner() >= 0 && !PracticeVisible(pProj->GetOwner()))
			pProj->Destroy();
		pProj = pNext;
	}
	for(auto *pEntity = m_pPracticeWorld->FindFirst(CGameWorld::ENTTYPE_LASER); pEntity;)
	{
		auto *pNext = pEntity->NextEntity();
		if(auto *pLaser = dynamic_cast<CLaser *>(pEntity))
			if(pLaser->GetOwner() >= 0 && !PracticeVisible(pLaser->GetOwner()))
				pLaser->Destroy();
		pEntity = pNext;
	}
	GameClient()->m_Tas.PopulateMapPickups(*m_pPracticeWorld);
	m_pPracticeStart = std::make_unique<CGameWorld>();
	m_pPracticeStart->CopyWorldClean(m_pPracticeWorld.get());
	m_pPracticeStart->m_LocalClientId = Id;
	for(int Conn = 0; Conn < 2; ++Conn)
	{
		m_aPracticeUser[Conn] = GameClient()->m_Controls.m_aInputData[Conn];
		m_aPracticeNeutral[Conn] = {};
		if(const int *pSent = Client()->GetInput(INT_MAX, Conn ^ g_Config.m_ClDummy))
			mem_copy(&m_aPracticeNeutral[Conn], pSent, sizeof(CNetObj_PlayerInput));
		auto &Neutral = m_aPracticeNeutral[Conn];
		Neutral.m_Direction = Neutral.m_Jump = Neutral.m_Hook = Neutral.m_WantedWeapon = 0;
		Neutral.m_Fire = (Neutral.m_Fire + (Neutral.m_Fire & 1)) & INPUT_STATE_MASK;
		Neutral.m_PlayerFlags = PLAYERFLAG_PLAYING;
		if(!Neutral.m_TargetX && !Neutral.m_TargetY)
			Neutral.m_TargetX = 1;
		if(auto *pChar = m_pPracticeWorld->GetCharacterById(m_aPracticeIds[Conn]))
		{
			m_aPracticePrevious[Conn] = *pChar->Core();
			m_aPracticeInputs[Conn] = *pChar->LatestInput();
		}
	}
	m_aSouls = {};
	m_aPortals = {};
	m_aPlayers = {};
	m_NumQueuedHits = 0;
	GameClient()->m_Particles.OnReset();
	GameClient()->m_DamageInd.OnReset();
	GameClient()->m_Sounds.OnReset();
	m_PracticeAccumulator = 0;
	g_Config.m_ClMioFastPractice = 1;
	GameClient()->m_WFlyViewActive = false;
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/practice", "Local practice active. mio_practice_restart resets; mio_practice 0 returns. The server receives released controls.");
}
void CMioRender::RestartPractice()
{
	if(!PracticeActive())
		return;
	m_pPracticeWorld->CopyWorldClean(m_pPracticeStart.get());
	m_pPracticeWorld->m_LocalClientId = GameClient()->m_aLocalIds[g_Config.m_ClDummy];
    for(auto &Bot : m_aPracticeBots) if(Bot.m_Id >= 0 && !m_pPracticeWorld->GetCharacterById(Bot.m_Id)) {
        auto *c = MioPractice::Spawn(*m_pPracticeWorld, Bot.m_Id, GameClient()->m_aLocalIds[g_Config.m_ClDummy], Bot.m_Start);
        if(c) { Bot.m_Previous = *c->Core(); Bot.m_Input = {}; }
    }

	m_PracticeAccumulator = 0;
	for(int Conn = 0; Conn < 2; ++Conn)
		if(auto *pChar = m_pPracticeWorld->GetCharacterById(m_aPracticeIds[Conn]))
		{
			m_aPracticePrevious[Conn] = *pChar->Core();
			m_aPracticeInputs[Conn] = *pChar->LatestInput();
			m_aPracticeUser[Conn] = GameClient()->m_Controls.m_aInputData[Conn];
		}
}
void CMioRender::UpdatePractice()
{
    // Commands only enqueue. Mutate detached physics at an update boundary.
    const int Queued=m_QueuedBotSpawns;
    m_QueuedBotSpawns=0;
    for(int i=0;i<Queued;++i) { SpawnPracticeBotNow(m_aQueuedBotMotion[i]); if(!PracticeActive()) break; }

	if((g_Config.m_ClMioFastPractice != 0) != PracticeActive())
		SetPractice(g_Config.m_ClMioFastPractice != 0);
	if(!PracticeActive())
		return;
	if(Client()->State() != IClient::STATE_ONLINE || GameClient()->m_Tas.IsRunning())
	{
		SetPractice(false);
		return;
	}
	// Connection changes invalidate the local world's character ownership.
	for(int Conn = 0; Conn < 2; ++Conn)
	{
		const int CurrentId = Conn == 1 && !Client()->DummyConnected() ? -1 : GameClient()->m_aLocalIds[Conn];
		if(CurrentId != m_aPracticeIds[Conn])
		{
			SetPractice(false);
			return;
		}
	}
	m_PracticeAccumulator += std::clamp(Client()->RenderFrameTime(), 0.f, .1f) * SERVER_TICK_SPEED * (g_Config.m_ClMioTimer ? g_Config.m_ClMioTimerSpeed / 100.f : 1.f);
	const bool UiActive = GameClient()->m_Menus.IsActive() || GameClient()->m_Menus.IsClickGuiActive() || GameClient()->m_Chat.IsActive() || GameClient()->m_GameConsole.IsActive();
	if(UiActive)
		m_PracticeAccumulator = 0;
	int Steps = 0;
	while(m_PracticeAccumulator >= 1.f && Steps++ < 15)
	{
		m_PracticeAccumulator -= 1.f;
		for(int Conn = 0; Conn < 2; ++Conn)
		{
			auto *pChar = m_pPracticeWorld->GetCharacterById(m_aPracticeIds[Conn]);
			if(!pChar)
				continue;
			auto &In = m_aPracticeInputs[Conn];
			const auto &User = GameClient()->m_Controls.m_aInputData[Conn];
			In.m_Direction = In.m_Jump = In.m_Hook = 0;
			if(Conn == g_Config.m_ClDummy || g_Config.m_ClMioAllDummyCopy || g_Config.m_ClDummyCopyMoves)
			{
				const auto &Pilot = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
				In.m_Direction = Pilot.m_Direction;
				In.m_Jump = Pilot.m_Jump;
				In.m_Hook = Pilot.m_Hook;
				const bool Fire = (Pilot.m_Fire & 1) != 0;
				if((In.m_Fire & 1) != Fire)
					In.m_Fire = (In.m_Fire + 1) & INPUT_STATE_MASK;
				In.m_TargetX = Pilot.m_TargetX;
				In.m_TargetY = Pilot.m_TargetY;
				In.m_WantedWeapon = Pilot.m_WantedWeapon;
				In.m_NextWeapon = (In.m_NextWeapon + ((User.m_NextWeapon - m_aPracticeUser[Conn].m_NextWeapon) & INPUT_STATE_MASK)) & INPUT_STATE_MASK;
				In.m_PrevWeapon = (In.m_PrevWeapon + ((User.m_PrevWeapon - m_aPracticeUser[Conn].m_PrevWeapon) & INPUT_STATE_MASK)) & INPUT_STATE_MASK;
			}
			else
				In.m_Fire = (In.m_Fire + (In.m_Fire & 1)) & INPUT_STATE_MASK;
			m_aPracticeUser[Conn] = User;
			MioPractice::EnableInteraction(*pChar);
            m_aPracticePrevious[Conn] = *pChar->Core();
			pChar->OnDirectInput(&In);
		}
		++m_pPracticeWorld->m_GameTick;
		for(int Conn = 0; Conn < 2; ++Conn)
			if(auto *pChar = m_pPracticeWorld->GetCharacterById(m_aPracticeIds[Conn]))
				pChar->OnPredictedInput(&m_aPracticeInputs[Conn]);
        for(auto &Bot : m_aPracticeBots) if(Bot.m_Id >= 0) if(auto *c = m_pPracticeWorld->GetCharacterById(Bot.m_Id)) {
            MioPractice::EnableInteraction(*c);
            Bot.m_Previous = *c->Core();
            auto &In = Bot.m_Input;
            MioPractice::DuelInput(*m_pPracticeWorld,*c,In,Bot.m_Motion,Bot.m_Attack,Bot.m_Hook,Bot.m_Jump);
            c->OnDirectInput(&In); c->OnPredictedInput(&In);
        }
		m_pPracticeWorld->Tick();
		// Consume only the detached world's events once, after the simulation step.
		for(auto *c = static_cast<CCharacter *>(m_pPracticeWorld->FindFirst(CGameWorld::ENTTYPE_CHARACTER)); c; c = static_cast<CCharacter *>(c->NextEntity()))
		{
			const auto *Core = c->Core();
			const int Events = Core->m_TriggeredEvents;
			if(Events & COREEVENT_AIR_JUMP) GameClient()->m_Effects.AirJump(Core->m_Pos, 1.f, g_Config.m_SndGame ? 1.f : 0.f);
			if(!g_Config.m_SndGame) continue;
			if(Events & COREEVENT_GROUND_JUMP) GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_PLAYER_JUMP, 1.f, Core->m_Pos);
			if(Events & COREEVENT_HOOK_ATTACH_GROUND) GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_GROUND, 1.f, Core->m_Pos);
			if(Events & COREEVENT_HOOK_HIT_NOHOOK) GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_NOATTACH, 1.f, Core->m_Pos);
			if(Events & COREEVENT_HOOK_ATTACH_PLAYER) GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, SOUND_HOOK_ATTACH_PLAYER, 1.f, Core->m_Pos);
		}
		for(const auto &Event : m_pPracticeWorld->m_PredictedEvents)
		{
			if(Event.m_EventId == NETEVENTTYPE_SOUNDWORLD && g_Config.m_SndGame)
				GameClient()->m_Sounds.PlayAt(CSounds::CHN_WORLD, Event.m_ExtraInfo, 1.f, Event.m_Pos);
			else if(Event.m_EventId == NETEVENTTYPE_HAMMERHIT) GameClient()->m_Effects.HammerHit(Event.m_Pos, 1.f, g_Config.m_SndGame ? 1.f : 0.f);
			else if(Event.m_EventId == NETEVENTTYPE_EXPLOSION) GameClient()->m_Effects.Explosion(Event.m_Pos, 1.f);
			else if(Event.m_EventId == NETEVENTTYPE_DAMAGEIND) GameClient()->m_Effects.DamageIndicator(Event.m_Pos, direction(Event.m_ExtraInfo / 256.f), 1.f);
		}
		m_pPracticeWorld->m_PredictedEvents.clear();
		if(!m_pPracticeWorld->GetCharacterById(m_aPracticeIds[g_Config.m_ClDummy]))
		{
			RestartPractice();
			break;
		}
	}
	OverridePracticeRender();
}
void CMioRender::OverridePracticeRender()
{
	if(!PracticeActive())
		return;
	for(int Conn = 0; Conn < 2; ++Conn)
	{
		const int Id = m_aPracticeIds[Conn];
		auto *pChar = m_pPracticeWorld->GetCharacterById(Id);
		if(!pChar || Id < 0 || !GameClient()->m_Snap.m_aCharacters[Id].m_Active)
			continue;
		auto &Data = GameClient()->m_aClients[Id];
		const auto &Previous = m_aPracticePrevious[Conn];
		Data.m_Predicted = *pChar->Core();
		Data.m_PrevPredicted = Previous;
		Previous.Write(&Data.m_RenderPrev);
		pChar->Core()->Write(&Data.m_RenderCur);
		Data.m_RenderCur.m_Weapon = Data.m_RenderPrev.m_Weapon = pChar->GetActiveWeapon();
		Data.m_RenderCur.m_AttackTick = Data.m_RenderPrev.m_AttackTick = Client()->GameTick(g_Config.m_ClDummy) - (m_pPracticeWorld->GameTick() - pChar->GetAttackTick());
		Data.m_IsPredicted = Data.m_IsPredictedLocal = true;
		Data.m_RenderPos = mix(Previous.m_Pos, pChar->Core()->m_Pos, std::clamp(m_PracticeAccumulator, 0.f, 1.f));
		if(Conn == g_Config.m_ClDummy)
			GameClient()->m_LocalCharacterPos = Data.m_RenderPos;
	}
}

void CMioRender::CapturePose(int Id, const CAnimState &State, const CTeeRenderInfo &Info, vec2 Pos, vec2 Dir, int Emote)
{
    if(Id < 0 || Id >= MAX_CLIENTS) return;
    auto &Pose = m_aVisualPoses[Id];
    Pose.m_CapturedAt=m_Time;
    Pose.m_WeaponValid=Pose.m_WeaponValid && Pose.m_WeaponCapturedAt==m_Time;
    Pose.m_Valid = true; Pose.m_State = State; Pose.m_Info = Info;
    Pose.m_Pos = Pos; Pose.m_Dir = Dir; Pose.m_Emote = Emote;
    Pose.m_pSkin = GameClient()->m_aClients[Id].m_pSkinInfo;
    const auto &Cur = GameClient()->m_aClients[Id].m_RenderCur;
    Pose.m_HookActive = Cur.m_HookState > 0;
    const auto &Prev = GameClient()->m_aClients[Id].m_RenderPrev;
    const float Intra = GameClient()->m_aClients[Id].m_IsPredicted ? Client()->PredIntraGameTick(g_Config.m_ClDummy) : Client()->IntraGameTick(g_Config.m_ClDummy);
    Pose.m_HookPos = mix(vec2(Prev.m_HookX,Prev.m_HookY),vec2(Cur.m_HookX,Cur.m_HookY),Intra);
    if(Cur.m_HookedPlayer >= 0 && Cur.m_HookedPlayer < MAX_CLIENTS) Pose.m_HookPos = GameClient()->m_aClients[Cur.m_HookedPlayer].m_RenderPos;
}
void CMioRender::CaptureWeapon(int Id, vec2 Pos, float Rotation, int Weapon, int Quad)
{
    if(Id < 0 || Id >= MAX_CLIENTS) return;
    auto &Pose = m_aVisualPoses[Id];
    Pose.m_WeaponCapturedAt=m_Time;
    Pose.m_WeaponValid = true; Pose.m_WeaponPos = Pos; Pose.m_WeaponRotation = Rotation; Pose.m_Weapon = Weapon; Pose.m_WeaponQuad = Quad;
}
void CMioRender::SpawnPracticeBot(int Motion)
{
    if(Client()->State()!=IClient::STATE_ONLINE || !GameClient()->m_Snap.m_pLocalCharacter) { GameClient()->Echo("Join a map and spawn your tee first."); return; }
    if(m_QueuedBotSpawns>=int(m_aQueuedBotMotion.size())) { GameClient()->Echo("Playground spawn queue is full."); return; }
    m_aQueuedBotMotion[m_QueuedBotSpawns++]=std::clamp(Motion,-1,1);
}
void CMioRender::SpawnPracticeBotNow(int Motion)
{
    if(!PracticeActive()) SetPractice(true);
    if(!PracticeActive()) { GameClient()->Echo("Join a map and spawn your tee before starting the playground."); return; }
    int Slot = -1;
    for(int i = 0; i < int(m_aPracticeBots.size()); ++i) if(m_aPracticeBots[i].m_Id < 0) { Slot = i; break; }
    if(Slot < 0) { GameClient()->Echo("Playground limit: 32 tees."); return; }
    int Id = MAX_CLIENTS - 1;
    while(Id >= 0 && m_pPracticeWorld->GetCharacterById(Id)) --Id;
    if(Id < 0) return;
    const int LocalId = m_aPracticeIds[g_Config.m_ClDummy];
    auto *Local = m_pPracticeWorld->GetCharacterById(LocalId);
    if(!Local) return;
    CNetObj_Character Net{}; Local->Core()->Write(&Net);
    const auto Position=MioPractice::SpawnPosition(*m_pPracticeWorld,Local->Core()->m_Pos);
    if(!Position) { GameClient()->Echo("No free space for a practice tee nearby."); return; }
    Net.m_X=round_to_int(Position->x); Net.m_Y=round_to_int(Position->y); Net.m_VelX = Net.m_VelY = 0; Net.m_HookState = HOOK_IDLE; Net.m_HookedPlayer = -1; Net.m_Weapon = WEAPON_HAMMER;
    auto *Bot = MioPractice::Spawn(*m_pPracticeWorld, Id, LocalId, Net);
    if(!Bot) return;
    auto &Entry = m_aPracticeBots[Slot]; Entry = {}; Entry.m_Id = Id; Entry.m_Motion = std::clamp(Motion, -1, 1); Entry.m_Previous = *Bot->Core(); Entry.m_Start = Net;
    char Message[128]; str_format(Message, sizeof(Message), "Playground tee %d spawned. :fakeplayer attack 0 %d enables hammer.", Slot + 1, Slot + 1); GameClient()->Echo(Message);
}
