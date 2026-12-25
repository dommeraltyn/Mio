#include "avoid.h"

#include "simulation.h"

#include <base/math.h>
#include <base/str.h>
#include <base/system.h>
#include <engine/serverbrowser.h>
#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/gameworld.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <chrono>

namespace OpenKrx
{
	CBlatantSettings SettingsFromConfig()
	{
		CBlatantSettings Settings;
		Settings.m_CheckTicks = g_Config.m_AvoidBlatantCheckTicks;
		Settings.m_KickInTicks = g_Config.m_AvoidKickInTicks;
		Settings.m_Nsif = g_Config.m_AvoidNsif != 0;
		Settings.m_PlayerPrediction = g_Config.m_AvoidPlayerPrediction != 0;
		Settings.m_Direction = g_Config.m_AvoidBlatantDirection != 0;
		Settings.m_Hook = g_Config.m_AvoidBlatantHook != 0;
		Settings.m_Death = g_Config.m_AvoidBlatantDeath != 0;
		Settings.m_Teles = g_Config.m_AvoidBlatantTeles != 0;
		Settings.m_Unfreeze = g_Config.m_AvoidBlatantUnfreezeTile != 0;
		Settings.m_UnfreezeTicks = g_Config.m_AvoidBlatantUnfreezeTicks;
		Settings.m_TrackPoint = g_Config.m_AvoidTrackPoints != 0;
		Settings.m_SafeTracking = g_Config.m_AvoidSafeAimTracking != 0;
		Settings.m_Aimbot = g_Config.m_AvoidBlatantAimbot != 0;
		Settings.m_Fov = g_Config.m_AvoidBlatantFov;
		Settings.m_Segments = g_Config.m_AvoidAimbotSegments;
		Settings.m_AimAssist = g_Config.m_AvoidAimAssistAimbot != 0;
		Settings.m_AutoAim = g_Config.m_AvoidAutoAimAimbot != 0;
		Settings.m_AutoDrag = g_Config.m_AvoidAutoDrag != 0;
		return Settings;
	}

	bool CAvoid::Active() const
	{
		// Mio: agent type 0 = legit, 1 = blatant (KRX native avoid).
		return g_Config.m_AvoidFreeze != 0 && g_Config.m_AvoidAgentType == 1;
	}

	bool AvoidCharacterFrozen(CGameClient *pGameClient, int ClientId)
	{
		// Authoritative freeze gate recovered from KRX's rocket save (2b43a0):
		// DDNet servers freeze through IsInFreeze, FNG and ninja need the snapshot.
		if(ClientId < 0 || ClientId >= MAX_CLIENTS)
			return false;
		const auto *pCharacter = pGameClient->m_GameWorld.GetCharacterById(ClientId);
		if(!pCharacter)
			return false;
		CServerInfo Info;
		pGameClient->Client()->GetServerInfo(&Info);
		const bool NamedDDNet = str_find_nocase(Info.m_aName, "DDNet") != nullptr;
		const bool Fng = str_find_nocase(Info.m_aGameType, "fng") != nullptr;
		if(!Fng && NamedDDNet)
			return pCharacter->m_FreezeTime > 0 || pCharacter->Core()->m_DeepFrozen || pCharacter->Core()->m_IsInFreeze;
		return pCharacter->m_FreezeTime > 0 || pGameClient->m_Snap.m_aCharacters[ClientId].m_Cur.m_Weapon == WEAPON_NINJA;
	}

	bool AvoidSuspendAfk(CGameClient *pGameClient)
	{
		// KRX afk protection (0x1402cc7a0): holding both direction keys without
		// touching the mouse while grounded parks the bot; after m_AvoidAfkTime
		// seconds it stops avoiding.
		if(g_Config.m_AvoidAfkProtection == 0)
			return false;
		static vec2 s_AfkMouse(0.0f, 0.0f);
		static int64_t s_AfkLastActivity = 0;
		bool Expired = false;
		if(g_Config.m_AvoidAfkTime != 0)
		{
			const int64_t Period = (int64_t)g_Config.m_AvoidAfkTime * time_freq();
			if(s_AfkLastActivity < time_get() - Period)
			{
				Expired = true;
				s_AfkLastActivity = time_get() - Period - 1;
			}
		}
		const int Slot = g_Config.m_ClDummy;
		const int Id = pGameClient->m_aLocalIds[Slot];
		bool Grounded = false;
		if(Id >= 0 && Id < MAX_CLIENTS)
		{
			const vec2 Pos = pGameClient->m_aClients[Id].m_RenderPos;
			Grounded = pGameClient->Collision()->CheckPoint(Pos + vec2(14, 19)) ||
				   pGameClient->Collision()->CheckPoint(Pos + vec2(-14, 19)) ||
				   (pGameClient->Collision()->GetMoveRestrictions(Pos + vec2(0, 18), 0.0f) & CANTMOVE_DOWN);
		}
		const vec2 Mouse = pGameClient->m_Controls.m_aMousePos[Slot];
		if((Grounded || Expired) && pGameClient->m_Controls.m_aInputDirectionLeft[Slot] && pGameClient->m_Controls.m_aInputDirectionRight[Slot] &&
			(s_AfkMouse.x != 0.0f || s_AfkMouse.y != 0.0f) && s_AfkMouse == Mouse)
			return Expired;
		s_AfkMouse = Mouse;
		s_AfkLastActivity = time_get();
		return false;
	}

	void CAvoid::Render(CGameClient *pGameClient)
	{
		if(!Active() || pGameClient->Client()->State() != IClient::STATE_ONLINE ||
			(!g_Config.m_AvoidDrawAimbot && !g_Config.m_AvoidDrawTrackPoint))
			return;
		const int Slot = g_Config.m_ClDummy;
		const int Id = pGameClient->m_aLocalIds[Slot];
		const auto *pLocal = pGameClient->m_GameWorld.GetCharacterById(Id);
		if(!pLocal)
			return;
		auto *pGraphics = pGameClient->Graphics();
		// Mio (DDNet 19.8): MapScreenToWorld/GetScreen write to out-params.
		float aOldScreen[4];
		pGraphics->GetScreen(&aOldScreen[0], &aOldScreen[1], &aOldScreen[2], &aOldScreen[3]);
		const auto &Camera = pGameClient->m_Camera;
		float aWorld[4];
		pGraphics->MapScreenToWorld(Camera.m_Center.x, Camera.m_Center.y, 100, 100, 100, 0, 0, pGraphics->ScreenAspect(), Camera.m_Zoom, aWorld);
		pGraphics->MapScreen(aWorld[0], aWorld[1], aWorld[2], aWorld[3]);
		const vec2 From = pGameClient->m_LocalCharacterPos;
		const float HookLength = pGameClient->m_aTuning[0].m_HookLength;
		const auto Draw = [&](vec2 Point, ColorRGBA Circle, ColorRGBA Line) {
			pGraphics->TextureClear();
			pGraphics->QuadsBegin();
			pGraphics->SetColor(Circle);
			pGraphics->DrawCircle(Point.x, Point.y, 3.25f, 64);
			if(distance(From, Point) >= 1.0f)
			{
				const vec2 Offset = normalize(vec2(Point.y - From.y, From.x - Point.x)) * (0.75f * Camera.m_Zoom);
				pGraphics->SetColor(Line);
				IGraphics::CFreeformItem Quad(Point - Offset, Point + Offset, From - Offset, From + Offset);
				pGraphics->QuadsDrawFreeform(&Quad, 1);
			}
			pGraphics->QuadsEnd();
		};
		if(g_Config.m_AvoidDrawAimbot && g_Config.m_AvoidBlatantAimbot)
		{
			m_Planner.ExpireAimPoints(pLocal->m_Pos, HookLength);
			if(g_Config.m_AvoidAimAssistAimbot && m_Planner.AssistPoint())
				Draw(*m_Planner.AssistPoint(), ColorRGBA(0, 0, 1, .5f), ColorRGBA(1, 1, 1, .5f));
			if(g_Config.m_AvoidAutoAimAimbot && m_Planner.AutoAimPoint())
				Draw(*m_Planner.AutoAimPoint(), ColorRGBA(1, 0, 0, .5f), ColorRGBA(1, 1, 1, .5f));
		}
		if(g_Config.m_AvoidDrawTrackPoint && g_Config.m_AvoidTrackPoints && m_Planner.TrackPoint())
		{
			const vec2 Mouse = pGameClient->m_Controls.m_aMousePos[Slot];
			const vec2 Quantized((int)Mouse.x, (int)Mouse.y);
			bool Hookable = false;
			if(Quantized != vec2(0, 0))
			{
				const vec2 To = pLocal->m_Pos + normalize(Quantized) * (HookLength - 28.0f);
				vec2 Hit = To;
				int Tele = 0;
				Hookable = pGameClient->IntersectCharacter(pLocal->m_Pos, To, Hit, Id) == -1 &&
					pGameClient->Collision()->IntersectLineTeleHook(pLocal->m_Pos, To, &Hit, nullptr, &Tele) == TILE_SOLID && Hit != vec2(0, 0);
			}
			Draw(*m_Planner.TrackPoint(), ColorRGBA(0, 1, 0, .7f), Hookable ? ColorRGBA(1, 1, 1, .7f) : ColorRGBA(1, 1, 0, 1));
		}
		pGraphics->MapScreen(aOldScreen[0], aOldScreen[1], aOldScreen[2], aOldScreen[3]);
	}

	void CAvoid::OnReset()
	{
		m_Planner.Reset();
		m_WasActive = false;
		m_LastClientId = -1;
		m_LastSlot = -1;
		m_OwnsHook = false;
	}

	CNetObj_PlayerInput CAvoid::AdjustInput(CGameClient *pGameClient, CNetObj_PlayerInput Input, int ClientId, vec2 MouseAim, bool ManualHook)
	{
		// Changing implementation invalidates only its transient plan, not settings.
		if(g_Config.m_AvoidAgentType != 1 && m_WasActive)
			OnReset();
		if(!Active() || ClientId < 0 || pGameClient->Client()->State() != IClient::STATE_ONLINE ||
			pGameClient->m_Snap.m_SpecInfo.m_Active || !pGameClient->m_Snap.m_pLocalCharacter ||
			!(Input.m_PlayerFlags & PLAYERFLAG_PLAYING))
		{
			// Original cc620 skips transient gates without clearing its agent.
			// Connection/tee changes still discard plans through OnReset below.
			if(pGameClient->Client()->State() != IClient::STATE_ONLINE && m_WasActive)
				OnReset();
			return Input;
		}
		// 2cc7a0 is an early gate; it preserves the saved planner state.
		if(AvoidSuspendAfk(pGameClient))
			return Input;
		// A respawn/dummy switch must not consume another tee's stored NSIF plan.
		if(m_LastClientId != ClientId || m_LastSlot != g_Config.m_ClDummy)
		{
			m_Planner.Reset();
			m_OwnsHook = false;
		}
		m_LastClientId = ClientId;
		m_LastSlot = g_Config.m_ClDummy;
		// Tile9 is checked at the predicted position, not the interpolated render
		// position (which can be on the other side of a tile).
		const auto *pPredicted = pGameClient->m_RegularPredictedWorld.GetCharacterById(ClientId);
		const vec2 LocalPos = pPredicted ? pPredicted->m_Pos : pGameClient->m_LocalCharacterPos;
		const vec2 TilePos(static_cast<int>(LocalPos.x), static_cast<int>(LocalPos.y));
		if(pPredicted && pGameClient->m_aClients[ClientId].m_Super &&
			pGameClient->Collision()->GetTileIndex(pGameClient->Collision()->GetPureMapIndex(TilePos)) == TILE_FREEZE)
			return Input;
		const CBlatantSettings Settings = SettingsFromConfig();
		auto pSimulation = CreateSimulation(pGameClient, ClientId, Settings.m_PlayerPrediction);
		// KRX gates on the authoritative world while the search runs on the
		// predicted world. A predicted freeze must not clear NSIF/skip unfreeze.
		const bool AuthoritativeFrozen = AvoidCharacterFrozen(pGameClient, ClientId);
		if(!pSimulation->Valid() || AuthoritativeFrozen)
		{
			if(g_Config.m_AvoidDebug && pSimulation->Valid() && (m_DebugCounter++ % 20) == 0)
			{
				const vec2 Pos = pSimulation->Position();
				dbg_msg("avoid", "cid=%d pos=%.0f,%.0f frozen=1 decision=0 before_dir=%d", ClientId, Pos.x, Pos.y, Input.m_Direction);
			}
			m_OwnsHook = false;
			return Input;
		}
		m_Planner.SetSettings(Settings);
		const vec2 Pos = pSimulation->Position();
		const auto Start = std::chrono::steady_clock::now();
		// Rocket releases after Avoid. A later NSIF reuse must simulate and emit
		// the current fire counter, otherwise the old odd counter can latch fire.
		m_Planner.SynchronizeFireCounter(Input.m_Fire);
		auto Decision = m_Planner.Decide(*pSimulation, Input, MouseAim);
		const auto Output = Decision.value_or(Input);
		m_OwnsHook = !ManualHook && Output.m_Hook != 0 && (m_OwnsHook || Input.m_Hook == 0);
		const auto Elapsed = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - Start).count();
		const bool Changed = Decision && (Decision->m_Direction != Input.m_Direction || Decision->m_Hook != Input.m_Hook || Decision->m_Jump != Input.m_Jump ||
			Decision->m_TargetX != Input.m_TargetX || Decision->m_TargetY != Input.m_TargetY);
		if(g_Config.m_AvoidDebug && (Changed || (m_DebugCounter++ % 20) == 0))
		{
			dbg_msg("avoid", "cid=%d pos=%.0f,%.0f decision=%d dir=%d hook=%d jump=%d before_dir=%d before_hook=%d manual_hook=%d took=%lldus tick=%d aim=%d,%d->%d,%d check=%d kick=%d",
				ClientId, Pos.x, Pos.y, Decision.has_value() ? 1 : 0,
				Decision ? Decision->m_Direction : 0, Decision ? Decision->m_Hook : 0, Decision ? Decision->m_Jump : 0,
				Input.m_Direction, Input.m_Hook, ManualHook ? 1 : 0, (long long)Elapsed, pGameClient->m_RegularPredictedWorld.GameTick(),
				Input.m_TargetX, Input.m_TargetY, Output.m_TargetX, Output.m_TargetY, Settings.m_CheckTicks, Settings.m_KickInTicks);
		}
		if(g_Config.m_AvoidDebug && Elapsed > 20000)
			dbg_msg("avoid", "WARNING slow decide: %lldus", (long long)Elapsed);
		m_WasActive = true;
		if(!Decision)
		{
			// KRX retries on the next input tick; a cooldown misses short rescue windows.
			return Input;
		}
		// KRX writes the whole 40-byte input slot: fire, weapons and flags come
		// from the snapshot the planner started with.
		Input = *Decision;
		return Input;
	}
}
