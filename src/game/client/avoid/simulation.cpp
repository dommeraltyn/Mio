#include "simulation.h"

#include <engine/shared/config.h>

#include <game/client/gameclient.h>
#include <game/client/prediction/entities/character.h>
#include <game/collision.h>
#include <game/mapitems.h>

namespace OpenKrx
{
	std::unique_ptr<IBlatantSimulation> CGameWorldSimulation::Clone() const
	{
		auto pResult = std::make_unique<CGameWorldSimulation>();
		pResult->CopyFrom(m_World, m_LocalClientId);
		pResult->m_pGameClient = m_pGameClient;
		pResult->m_Teles = m_Teles;
		pResult->m_TeleLatched = m_TeleLatched;
		return pResult;
	}

	void CGameWorldSimulation::CopyFrom(const CGameWorld &SourceWorld, int LocalClientId)
	{
		// Mio: CopyWorldClean is the isolated copy (no parent/child links), so
		// deleting pruned characters and ticking never touch the live world.
		m_World.CopyWorldClean(const_cast<CGameWorld *>(&SourceWorld));
		m_LocalClientId = LocalClientId;
		m_pLocal = LocalClientId >= 0 ? m_World.GetCharacterById(LocalClientId) : nullptr;
		m_pGameClient = nullptr;
		m_Teles = false;
		m_TeleLatched = false;
	}

	void CGameWorldSimulation::PreparePlayers(bool PredictPlayers, CGameClient *pGameClient)
	{
		m_pGameClient = pGameClient;
		if(!m_pLocal)
			return;
		// 0x1402cd0c0: discard inactive/other-team/distant tees, then remove all
		// remaining non-local tees when krx_avoidtileplayerprediction is disabled.
		const float Radius = HookLength() + 56.0f;
		for(int Id = 0; Id < MAX_CLIENTS; ++Id)
		{
			auto *pCharacter = m_World.GetCharacterById(Id);
			if(!pCharacter || Id == m_LocalClientId || pCharacter->m_IsLocal)
				continue;
			if(!PredictPlayers || distance(m_pLocal->m_Pos, pCharacter->m_Pos) > Radius ||
				(pGameClient && ((!pGameClient->m_Snap.m_aCharacters[Id].m_Active && pCharacter->m_SnapTicks > 10) || pGameClient->IsOtherTeam(Id))))
				delete pCharacter;
		}
	}

	void CGameWorldSimulation::Tick(const CNetObj_PlayerInput &Input)
	{
		if(!m_pLocal)
			return;
		m_pLocal->OnDirectInput(&Input);
		++m_World.m_GameTick;
		m_pLocal->OnPredictedInput(&Input);
		m_World.Tick();
		m_pLocal = m_World.GetCharacterById(m_LocalClientId);
		if(m_Teles && !m_TeleLatched && m_pLocal)
		{
			// KRX marks tele-ins as terminal hazards when krx_avoid_tile_blatant_teles
			// is on; implemented here so ordinary client prediction stays untouched.
			const int Index = m_World.Collision()->GetPureMapIndex(m_pLocal->m_Pos);
			if(m_World.Collision()->IsTeleport(Index) || m_World.Collision()->IsEvilTeleport(Index) ||
				m_World.Collision()->IsCheckTeleport(Index) || m_World.Collision()->IsCheckEvilTeleport(Index))
				m_TeleLatched = true;
		}
	}

	bool CGameWorldSimulation::Frozen() const
	{
		// 2cc900/cd750 read tile contact and deep freeze, not the live freeze timer.
		if(!m_pLocal)
			return true;
		return m_TeleLatched || m_pLocal->m_FreezeTime > 0 || m_pLocal->Core()->m_DeepFrozen || m_pLocal->Core()->m_IsInFreeze;
	}

	bool CGameWorldSimulation::OnUnfreezeTile() const
	{
		if(!m_pLocal)
			return false;
		// KRX's custom 0x14023cd10 returns the raw game-layer tile. DDNet's
		// GetCollisionAt filters out tile 11 entirely, so it cannot be used here.
		const vec2 Pos(static_cast<int>(m_pLocal->m_Pos.x), static_cast<int>(m_pLocal->m_Pos.y));
		return m_World.Collision()->GetTileIndex(m_World.Collision()->GetPureMapIndex(Pos)) == TILE_UNFREEZE;
	}

	vec2 CGameWorldSimulation::Position() const
	{
		return m_pLocal ? m_pLocal->m_Pos : vec2(0.0f, 0.0f);
	}

	float CGameWorldSimulation::HookLength() const
	{
		// 2cd0c0/2b3980/4460 read the first tuning slot directly; this is
		// independent of the local character's tune zone and dummy slot.
		if(m_pGameClient)
			return m_pGameClient->m_aTuning[0].m_HookLength;
		return m_pLocal ? m_pLocal->GlobalTuning()->m_HookLength : 380.0f;
	}

	std::optional<vec2> CGameWorldSimulation::HookPoint(vec2 Aim) const
	{
		if(!m_pLocal)
			return std::nullopt;
		// 0x1402b3980 first quantizes the aim as an input, then probes the full
		// hook radius irrespective of the mouse's distance from the tee.
		const vec2 QuantizedAim(static_cast<int>(Aim.x), static_cast<int>(Aim.y));
		if(QuantizedAim == vec2(0.0f, 0.0f))
			return std::nullopt;
		const vec2 To = m_pLocal->m_Pos + normalize(QuantizedAim) * (HookLength() - 28.0f);
		vec2 HitPos = To;
		// KRX tests against interpolated live character positions before tracing
		// the map. Keep that test independent of the speculative movement world.
		if(m_pGameClient && m_pGameClient->IntersectCharacter(m_pLocal->m_Pos, To, HitPos, m_LocalClientId) != -1)
			return std::nullopt;
		int TeleNumber = 0;
		const int Hit = m_World.Collision()->IntersectLineTeleHook(m_pLocal->m_Pos, To, &HitPos, nullptr, &TeleNumber);
		if(Hit == TILE_SOLID && HitPos != vec2(0, 0))
			return HitPos;
		return std::nullopt;
	}

	std::unique_ptr<IBlatantSimulation> CreateSimulation(CGameClient *pGameClient, int ClientId, bool PredictPlayers)
	{
		auto pResult = std::make_unique<CGameWorldSimulation>();
		// 0x1402cd0c0 always starts from the predicted world. Player prediction
		// only decides whether the snapshot contains other tees. A missing
		// predicted local tee makes the search fail; falling back to the
		// authoritative world would silently plan from a different point in time.
		pResult->CopyFrom(pGameClient->m_RegularPredictedWorld, ClientId);
		pResult->PreparePlayers(PredictPlayers, pGameClient);
		pResult->SetTeles(g_Config.m_AvoidFreeze != 0 && g_Config.m_AvoidAgentType == 1 && g_Config.m_AvoidBlatantTeles != 0);
		return pResult;
	}
}
