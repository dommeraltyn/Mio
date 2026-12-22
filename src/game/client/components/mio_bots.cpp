/* (c) MioClient bot mod. Spawn Block (Combat) + shared probes + settings persistence.
 *
 * This file is compiled as part of the controls.cpp translation unit (see the bottom of
 * controls.cpp). It must NOT be added to CMakeLists.txt as well.
 */
#include "mio_bots.h"
#include "mio_block_planner.h"
#include "mio_block_api.h"
#include "mio_chat_bot.h"
#include <engine/map.h>

#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/freeze_utils.h>

SMioBotsSettings g_MioBots;

// ---------------------------------------------------------------------------
// Movement probe: would walking in `Dir` drop the tee into a pit / death /
// (optionally) freeze? Simulated in a detached copy of the prediction world
// with the same technique as the hold-jump probe in ApplyMioAssists.
// ---------------------------------------------------------------------------
bool MioMoveDangerous(CGameWorld &World, int LocalId, int Dir, bool CheckFreeze, int Horizon)
{
        if(Dir == 0)
                return false;
        CCharacter *pStart = World.GetCharacterById(LocalId);
        if(!pStart || !pStart->IsGrounded())
                return false; // the guard only makes sense from solid ground

        CGameWorld Check;
        Check.CopyWorldClean(&World);
        Check.m_LocalClientId = LocalId;
        Check.m_WorldConfig.m_PredictEvents = false;
        Check.m_WorldConfig.m_PredictFreeze = true;
        Check.m_WorldConfig.m_PredictTiles = true;
        Check.m_PredictedEvents.clear();

        CNetObj_PlayerInput Probe = {};
        Probe.m_Direction = Dir;
        Probe.m_TargetY = -1;

        CCharacter *pChar = Check.GetCharacterById(LocalId);
        if(!pChar)
                return false;
        for(int Step = 0; Step < Horizon; ++Step)
        {
                const vec2 Before = pChar->Core()->m_Pos;
                pChar->OnDirectInput(&Probe);
                ++Check.m_GameTick;
                pChar->OnPredictedInput(&Probe);
                Check.Tick();
                pChar = Check.GetCharacterById(LocalId);
                if(!pChar)
                        return true; // died on the way
                const vec2 After = pChar->Core()->m_Pos;
                if(FreezePrediction::Frozen(*pChar) ||
                        (CheckFreeze && FreezePrediction::Touches(Check, LocalId, Before, After)))
                        return CheckFreeze; // freeze only counts as danger when asked for
                if(!pChar->IsGrounded())
                {
                        // airborne after a plain walk: is there anything to land on below?
                        bool GroundBelow = false;
                        for(int k = 1; k <= 6 && !GroundBelow; ++k)
                        {
                                const vec2 Below = After + vec2(0.0f, 32.0f * k);
                                const int Index = Check.Collision()->GetPureMapIndex(Below);
                                const int Tile = Check.Collision()->GetTileIndex(Index);
                                const int Front = Check.Collision()->GetFrontTileIndex(Index);
                                if(Tile == TILE_SOLID || Front == TILE_SOLID)
                                        GroundBelow = true;
                                else if(FreezePrediction::Tile(Tile) || FreezePrediction::Tile(Front) || Tile == TILE_DEATH || Front == TILE_DEATH)
                                        return true; // falls into freeze or death
                        }
                        if(!GroundBelow)
                                return true; // nothing below within 6 tiles: walking off a real edge
                }
        }
        return false;
}

// Collision-only fallback for tees without prediction (unpredicted dummy).
static bool MioBlindDirDangerous(CCollision *pCollision, vec2 Pos, int Dir)
{
        if(!pCollision || Dir == 0)
                return false;
        const vec2 Ahead = Pos + vec2(Dir * 34.0f, 0.0f);
        auto TileAt = [&](vec2 At, int *pGame = nullptr) -> bool {
                const int Index = pCollision->GetPureMapIndex(At);
                const int Game = pCollision->GetTileIndex(Index);
                const int Front = pCollision->GetFrontTileIndex(Index);
                if(pGame)
                        *pGame = Game;
                return FreezePrediction::Tile(Game) || FreezePrediction::Tile(Front) || Game == TILE_DEATH || Front == TILE_DEATH;
        };
        if(TileAt(Ahead))
                return true; // freeze/death right in front
        for(int k = 1; k <= 6; ++k)
        {
                int Game = TILE_AIR;
                if(TileAt(Ahead + vec2(0.0f, 32.0f * k), &Game))
                        return true; // the drop ends in freeze/death
                if(Game == TILE_SOLID)
                        return false; // a floor to land on
        }
        return true; // a pit
}

// ---------------------------------------------------------------------------
// Spawn Block
// ---------------------------------------------------------------------------
bool CControls::SpawnBlockEnabled() const
{
        return MioPremiumFeature(g_MioBots.m_SpawnBlock) != 0;
}

bool CControls::SpawnBlockBothEnabled() const
{
	return SpawnBlockEnabled() && !GameClient()->MioFlyActive();
}

void CControls::ResetSpawnBlock(int Connection)
{
	MioBlock::CancelApi(m_aSpawnBlock[Connection]);
        m_aSpawnBlock[Connection] = {};
}

void CControls::ResetSpawnBlockAll()
{
        ResetSpawnBlock(0);
        ResetSpawnBlock(1);
	for(auto &State : m_aManagedSpawnBlock)
	{
		MioBlock::CancelApi(State);
		State = {};
	}
}

bool CControls::SpawnBlockInput(int Connection, CNetObj_PlayerInput *pInput, const CNetObj_PlayerInput *pUserInput, int ManagedSlot, int ManagedId)
{
        CGameClient *pGC = GameClient();
	if(ManagedSlot < 0 || ManagedSlot > MIO_DUMMY_LIMIT)
		return false;
	// Connection 0 is always the main tee, even when the dummy is selected.
	// The dummy-manager AI must never take over that connection.
	const bool DummyAi = g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled;
	if(DummyAi && ManagedSlot == 0 && Connection == 0)
	{
		ResetSpawnBlock(0);
		return false;
	}
	if(!SpawnBlockEnabled() || !pGC || pGC->MioFlyActive() || !pGC->m_Snap.m_pGameInfoObj || (pGC->m_Snap.m_pGameInfoObj->m_GameStateFlags & GAMESTATEFLAG_GAMEOVER) || (!DummyAi && pGC->m_Snap.m_SpecInfo.m_Active))
		return false;
        if(!DummyAi && pUserInput && (pUserInput->m_Hook & 1))
        {
                // the player grabbed the hook themselves: manual play wins until they release
                ResetSpawnBlock(Connection);
                return false;
        }

	if(DummyAi)
		pInput->m_PlayerFlags = (pInput->m_PlayerFlags & ~(PLAYERFLAG_CHATTING | PLAYERFLAG_IN_MENU)) | PLAYERFLAG_PLAYING;
        auto &World = pGC->m_RegularPredictedWorld;
        const int Id = ManagedSlot ? ManagedId : pGC->m_aLocalIds[Connection];
        if(Id < 0 || Id >= MAX_CLIENTS || !pGC->m_Snap.m_aCharacters[Id].m_Active)
                return false;
        CCharacter *pLocal = World.GetCharacterById(Id);
        const int MateId = pGC->m_aLocalIds[!Connection]; // our other tee — never a target
        SMioBlockState &State = ManagedSlot ? m_aManagedSpawnBlock[ManagedSlot - 1] : m_aSpawnBlock[Connection];
	// The inactive classic dummy does not advance its own prediction clock.
	// All tees are evaluated against this shared predicted world timeline.
	const int Tick = Client()->PredGameTick(g_Config.m_ClDummy);
	if(State.m_ClientId != Id || Tick < State.m_Tick)
	{
		MioBlock::CancelApi(State);
		State = {};
	}
	State.m_ClientId = Id;
	if(State.m_Tick == Tick)
	{
		const int Flags = pInput->m_PlayerFlags;
		*pInput = State.m_Input;
		pInput->m_PlayerFlags = Flags;
		return true;
	}
	State.m_Tick = Tick;

	// ── current tee state (predicted when available, snapshot otherwise) ──
	vec2 Pos(0.0f, 0.0f);
	float HookLength = 380.0f;
	int HookState = HOOK_IDLE;
        int HookedPlayer = -1;
        bool Grounded = true;
        bool Frozen = false;
        if(pLocal)
        {
                Pos = pLocal->Core()->m_Pos;
                HookLength = pLocal->Core()->m_Tuning.m_HookLength;
                HookState = pLocal->Core()->m_HookState;
                HookedPlayer = pLocal->Core()->HookedPlayer();
                Grounded = pLocal->IsGrounded();
                Frozen = FreezePrediction::Frozen(*pLocal);
	}
	else
	{
		const auto &Cur = pGC->m_Snap.m_aCharacters[Id].m_Cur;
                Pos = vec2(Cur.m_X, Cur.m_Y);
                HookedPlayer = -1;
		if(Cur.m_HookedPlayer >= 0 && Cur.m_HookedPlayer < MAX_CLIENTS)
			HookedPlayer = Cur.m_HookedPlayer;
		const auto &SnapshotClient = pGC->m_aClients[Id];
		Frozen = SnapshotClient.m_DeepFrozen || SnapshotClient.m_LiveFrozen ||
			 SnapshotClient.m_FreezeEnd == -1 || SnapshotClient.m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy) ||
			 SnapshotClient.m_Predicted.m_IsInFreeze;
	}
	if(!Frozen)
		State.m_FrozenSince = -1;
	else
	{
		if(State.m_FrozenSince < 0 || Tick < State.m_FrozenSince)
			State.m_FrozenSince = Tick;
		const int Delay = std::clamp(g_MioBots.m_SpawnBlockFreezeReset, 1, 10) * SERVER_TICK_SPEED;
		if(Tick - State.m_FrozenSince >= Delay && (State.m_LastReset < 0 || Tick - State.m_LastReset >= SERVER_TICK_SPEED * 3))
		{
			CMsgPacker Kill(NETMSGTYPE_CL_KILL, false);
			if(ManagedSlot)
				Client()->DummyManagerRespawn(ManagedSlot);
			else
				Client()->SendMsg(Connection, &Kill, MSGFLAG_VITAL);
			State.m_LastReset = Tick;
			++State.m_ResetCount;
			char aMessage[128];
			str_format(aMessage, sizeof(aMessage), "spawn-reset connection=%d client=%d frozen-ticks=%d delay=%d", Connection, Id, Tick - State.m_FrozenSince, Delay);
			Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/bots", aMessage);
			State.m_FrozenSince = Tick;
		}
	}
	const float Reach = (g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled) ? std::max(1600.f, HookLength) : std::min((float)std::clamp(g_MioBots.m_SpawnBlockRange, 32, 1200), HookLength);

	// ── target selection: other tees only, NEVER our own two tees ──
	bool aOwn[MAX_CLIENTS]{};
	aOwn[Id] = true;
	for(int LocalId : pGC->m_aLocalIds)
		if(LocalId >= 0 && LocalId < MAX_CLIENTS)
			aOwn[LocalId] = true;
	if(MateId >= 0 && MateId < MAX_CLIENTS)
		aOwn[MateId] = true;
	for(int Slot = 1; Slot <= MIO_DUMMY_LIMIT; ++Slot)
	{
		const int OwnId = Client()->DummyManagerClientId(Slot);
		if(OwnId >= 0 && OwnId < MAX_CLIENTS)
			aOwn[OwnId] = true;
	}
	const auto IsOwn = [&](int Other) { return Other >= 0 && Other < MAX_CLIENTS && aOwn[Other]; };
	const int MyTeam = pGC->m_Teams.Team(Id);
	int BestId = -1;
	float BestScore = 1e30f;
	for(int Other = 0; Other < MAX_CLIENTS; ++Other)
        {
		if(IsOwn(Other))
			continue; // the hard ban on hooking our own tees
		if(!pGC->m_Snap.m_aCharacters[Other].m_Active)
			continue;
		const int OtherTeam = pGC->m_Teams.Team(Other);
		if(MyTeam != 0 && OtherTeam == MyTeam)
                        continue; // teammates count as "ours" too
                CCharacter *pOther = World.GetCharacterById(Other);
                const bool CanTouch = pLocal ? pLocal->CanCollide(Other) : ((MyTeam == 0 && OtherTeam == 0) || (MyTeam != 0 && OtherTeam == MyTeam));
                if(!CanTouch)
                        continue; // cross-team tees cannot be hooked or hammered anyway
                const auto &Snapshot = pGC->m_Snap.m_aCharacters[Other].m_Cur;
                const vec2 OtherPos = pOther ? pOther->Core()->m_Pos : vec2(Snapshot.m_X, Snapshot.m_Y);
                const float Dist = distance(Pos, OtherPos);
                if(Dist > Reach)
                        continue;
                const auto &OtherData = pGC->m_aClients[Other];
                const bool VictimFrozen = (pOther && (FreezePrediction::Frozen(*pOther) || FreezePrediction::At(World, Other, OtherPos))) ||
                    OtherData.m_DeepFrozen || OtherData.m_LiveFrozen || OtherData.m_FreezeEnd == -1 ||
                    OtherData.m_FreezeEnd > Client()->GameTick(g_Config.m_ClDummy) || OtherData.m_Predicted.m_IsInFreeze;
                if(VictimFrozen)
                    continue;
                const int OtherHooked = pOther ? pOther->Core()->HookedPlayer() : Snapshot.m_HookedPlayer;
                const int Age = Client()->GameTick(g_Config.m_ClDummy) - Snapshot.m_AttackTick;
                float Score = DummyAi ? -MioCombat::TargetPriority(Dist, OtherHooked == Id, HookedPlayer == Other,
                    Other == State.m_Target, Snapshot.m_AttackTick > 0 && Age >= 0 && Age < 150) : Dist;
                vec2 End = OtherPos;
                pGC->Collision()->IntersectLineTeleHook(Pos, End, &End, nullptr);
                if(distance(End, OtherPos) > 24.0f)
                        Score += DummyAi ? 700.f : 150.f; // unreachable targets lose priority
                vec2 Hit;
                auto *pFirst = World.IntersectCharacter(Pos, OtherPos, 0.f, Hit, pLocal, Id);
		if(pFirst && IsOwn(pFirst->GetCid()))
			continue; // one of our own tees blocks the hook line: never shoot into it
		if(!DummyAi && Other == State.m_Target)
			Score -= 40.0f; // stay with the current victim while it is in reach
		if(Score < BestScore)
                {
                        BestScore = Score;
                        BestId = Other;
                }
        }
	vec2 ChatWaypoint;
	bool HasChatWaypoint = DummyAi && pLocal && !Frozen && MioBlock::g_UseChatApi &&
		MioBlock::ChatTactics(Http(), World, Id, ManagedSlot, aOwn, BestId, ChatWaypoint);
	if(!HasChatWaypoint && DummyAi && pLocal && !Frozen && BestId < 0 && GameClient()->Map())
		HasChatWaypoint = MioCombat::GuardGoal(World, Id, GameClient()->Map()->BaseName(), ChatWaypoint);
        State.m_Target = BestId;
        CCharacter *pTarget = BestId >= 0 ? World.GetCharacterById(BestId) : nullptr;
        const bool HasTarget = BestId >= 0;
        vec2 TargetPos = Pos;
        if(HasTarget)
        {
                const auto &Snapshot = pGC->m_Snap.m_aCharacters[BestId].m_Cur;
                TargetPos = pTarget ? pTarget->Core()->m_Pos : vec2(Snapshot.m_X, Snapshot.m_Y);
        }

        // ── fresh output: neutral input, hammer as the block weapon ──
        pInput->m_Direction = 0;
        pInput->m_Jump = 0;
        pInput->m_Hook = 0;
	pInput->m_Fire = (State.m_Input.m_Fire + (State.m_Input.m_Fire & 1)) & INPUT_STATE_MASK;
	pInput->m_WantedWeapon = WEAPON_HAMMER + 1;

	// ── aimbot: lock onto the victim with hook-flight lead ──
	if(HasTarget)
	{
                vec2 Delta = TargetPos - Pos;
                if(HookedPlayer != BestId)
                {
                        const float Flight = std::clamp(length(Delta) / std::max(1.0f, pLocal ? (float)pLocal->Core()->m_Tuning.m_HookFireSpeed : 1800.0f), 0.0f, 8.0f);
                        const vec2 Lead = Delta + (pTarget ? pTarget->Core()->m_Vel : vec2(0, 0)) * Flight;
                        if(!pGC->Collision()->IntersectLineTeleHook(Pos, Pos + Lead, nullptr, nullptr))
                                Delta = Lead;
                }
                if(length(Delta) < 0.01f)
                        Delta = vec2(1, 0);
                Delta = normalize(Delta) * 1000.0f;
                pInput->m_TargetX = round_to_int(Delta.x);
                pInput->m_TargetY = round_to_int(Delta.y);
        }
        else if(!pInput->m_TargetX && !pInput->m_TargetY)
        {
                pInput->m_TargetY = -1;
        }

        const float TargetDist = HasTarget ? distance(Pos, TargetPos) : 1e9f;
        bool WantFire = false;

        if(pLocal)
        {
                // ── hook state machine (exact DDNet rules: fire from IDLE, release to re-fire) ──
                if(HookState == HOOK_GRABBED && HookedPlayer < 0)
                {
                        // hooked a wall: useless for blocking, drop it right away and re-aim
                        pInput->m_Hook = 0;
                        State.m_DragTicks = 0;
                }
                else if(HookState == HOOK_GRABBED && HookedPlayer >= 0)
                {
                        State.m_ReleaseTicks = 0;
			if(IsOwn(HookedPlayer))
			{
				// the hook latched onto our own tee: drop it instantly, never drag us
				pInput->m_Hook = 0;
				State.m_DragTicks = 0;
			}
			else if(HookedPlayer == State.m_Target && HasTarget)
			{
				++State.m_DragTicks;
                                // hammer the victim away while the hook keeps dragging it back
                                if(TargetDist < 92.0f && pLocal->GetReloadTimer() <= 0 && pLocal->GetActiveWeapon() == WEAPON_HAMMER)
                                        WantFire = true;
                                if(State.m_DragTicks > 55 || TargetDist > HookLength * 1.1f)
                                {
                                        pInput->m_Hook = 0; // drop the grab, re-hook from idle
                                        State.m_DragTicks = 0;
                                }
                                else
                                        pInput->m_Hook = 1;
			}
			else
                        {
                                pInput->m_Hook = 0; // old victim became frozen or was replaced: release immediately
                                State.m_DragTicks = 0;
                        }
                }
                else if(HookState == HOOK_RETRACTED || (HookState >= HOOK_RETRACT_START && HookState <= HOOK_RETRACT_END))
                {
                        pInput->m_Hook = 0; // let the hook go idle so it can fire again
                        State.m_DragTicks = 0;
                }
                else if(HookState == HOOK_IDLE)
                {
                        State.m_DragTicks = 0;
                        if(HasTarget && TargetDist <= Reach)
                                pInput->m_Hook = 1; // fire at the already led aim
                }
                else // HOOK_FLYING
                {
                        pInput->m_Hook = HasTarget ? 1 : 0;
                }
        }
        else
        {
                // ── blind mode (no dummy prediction): timer-driven hook and hammer ──
                ++State.m_BlindHookTicks;
                const int Phase = State.m_BlindHookTicks % 70;
                if(HasTarget)
                        pInput->m_Hook = Phase < 58 ? 1 : 0;
                if(State.m_Target >= 0 && (HookedPlayer == State.m_Target || TargetDist < 92.0f) && ++State.m_BlindFireTicks % 16 == 0)
                        WantFire = true;
        }

        // Hammer independently of hook state: retracting or a blocked hook must
        // never prevent a close-range hit.
        if(HasTarget && TargetDist < 63.0f && !pGC->Collision()->IntersectLine(Pos, TargetPos, nullptr, nullptr) &&
                (!pLocal || (pLocal->GetReloadTimer() <= 0 && pLocal->GetActiveWeapon() == WEAPON_HAMMER)))
                WantFire = true;

        // ── movement: fast a/d strafe, around freeze, never off an edge ──
        if(Frozen)
        {
		pInput->m_Jump = 0;
		pInput->m_Direction = 0;
		pInput->m_Hook = 0;
	}
	else
	{
		const bool Dragging = HasTarget && State.m_Target >= 0 && HookedPlayer == State.m_Target;
                int Dir = 0;
                if(Dragging)
                {
                        // while dragging, push toward the victim to keep the pull strong (also mid-air)
                        Dir = TargetPos.x > Pos.x + 8.0f ? 1 : TargetPos.x < Pos.x - 8.0f ? -1 : 0;
                }
                else if(Grounded || !pLocal)
                {
			// Approach a victim deliberately; never oscillate on the spawn.
			if(HasTarget && TargetDist > 80.f)
				Dir = TargetPos.x > Pos.x + 24.f ? 1 : TargetPos.x < Pos.x - 24.f ? -1 :
															      0;
			else if(pLocal && std::abs(pLocal->Core()->m_Vel.x) > 1.f)
				Dir = pLocal->Core()->m_Vel.x > 0 ? -1 : 1;
		}
		if(Dir)
		{
			if(pLocal)
                        {
                                if(MioMoveDangerous(World, Id, Dir, true))
                                {
                                        const int Other = -Dir;
                                        Dir = MioMoveDangerous(World, Id, Other, true) ? 0 : Other;
                                }
                        }
                        else if(MioBlindDirDangerous(pGC->Collision(), Pos, Dir))
                        {
                                const int Other = -Dir;
                                Dir = MioBlindDirDangerous(pGC->Collision(), Pos, Other) ? 0 : Other;
                        }
		}
		pInput->m_Direction = Dir;
	}

	if(pLocal && !Frozen && !MioBlock::g_UseChatApi)
	{
		const auto *pInfo = pGC->m_Snap.m_apPlayerInfos[Id];
		const int PredictedLead = std::max(0, World.m_GameTick - Client()->GameTick(g_Config.m_ClDummy));
		if(MioBlock::Api(Http(), World, Id, BestId, aOwn, Tick, ManagedSlot, pInfo ? pInfo->m_Latency : 0, PredictedLead, State, *pInput))
		{
			State.m_Input = *pInput;
			return true;
		}
	}
	else
		MioBlock::CancelApi(State);
	if((g_MioBots.m_SmartBlock || g_MioBots.m_ApiEnabled) && pLocal && !Frozen)
	{
		const auto *pInfo = pGC->m_Snap.m_apPlayerInfos[Id];
		const int PingTicks = pInfo ? (std::clamp(pInfo->m_Latency, 0, 400) * SERVER_TICK_SPEED + 999) / 1000 : 0;
		const int PredictedLead = std::max(0, World.m_GameTick - Client()->GameTick(g_Config.m_ClDummy));
		if(MioBlock::Plan(World, Id, BestId, aOwn, Tick, std::max(0, PingTicks - PredictedLead), State.m_Planner, *pInput, HasChatWaypoint ? &ChatWaypoint : nullptr))
		{
			State.m_Input = *pInput;
			return true;
		}
	}
	else
		State.m_Planner = {};

	if(pLocal && !Frozen)
	{
		FreezePrediction::SGuardOptions Safety;
		Safety.m_Kill = Safety.m_Tele = true;
		FreezePrediction::Guard(World, Id, *pInput, HasTarget ? TargetPos : Pos, Safety);
	}
	if(WantFire)
		pInput->m_Fire = (pInput->m_Fire + (pInput->m_Fire & 1) + 1) & INPUT_STATE_MASK;
	State.m_Input = *pInput;
	return true;
}

// ---------------------------------------------------------------------------
// Console commands + persistence (TCLIENT config domain)
// ---------------------------------------------------------------------------
void CControls::ConMioBotsSet(IConsole::IResult *pResult, void *pUserData)
{
	int Value = pResult->GetInteger(0);
	if(pUserData == &g_MioBots.m_SpawnBlockFreezeReset)
		Value = std::clamp(Value, 1, 10);
	*static_cast<int *>(pUserData) = Value;
}

void CControls::MioBotsConfigSave(IConfigManager *pConfigManager, void * /*pUserData*/)
{
        char aBuf[96];
	str_format(aBuf, sizeof(aBuf), "cl_mio_smart_block %d", g_MioBots.m_SmartBlock != 0);
	pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
	str_format(aBuf, sizeof(aBuf), "cl_mio_spawn_block_freeze_reset %d", std::clamp(g_MioBots.m_SpawnBlockFreezeReset, 1, 10));
	pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
	str_format(aBuf, sizeof(aBuf), "cl_mio_auto_rehook %d", g_MioBots.m_AutoRehook != 0);
	pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
	str_format(aBuf, sizeof(aBuf), "cl_mio_edge_block %d", g_MioBots.m_EdgeBlock);
	pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
	str_format(aBuf, sizeof(aBuf), "cl_mio_spawn_block %d", g_MioBots.m_SpawnBlock);
	pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
        str_format(aBuf, sizeof(aBuf), "cl_mio_spawn_block_range %d", g_MioBots.m_SpawnBlockRange);
        pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
        str_format(aBuf, sizeof(aBuf), "cl_mio_spawn_block_both %d", g_MioBots.m_SpawnBlockBoth);
        pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
        str_format(aBuf, sizeof(aBuf), "cl_mio_portal_duration %d", g_MioBots.m_PortalDurationMs);
        pConfigManager->WriteLine(aBuf, ConfigDomain::TCLIENT);
}

void CControls::MioBotsOnConsoleInit()
{
        Console()->Register("cl_mio_edge_block", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_EdgeBlock,
                "Movement: Edge Block — forbid walking off an edge");
#ifndef CONF_MIO_FREE
	Console()->Register("cl_mio_block_api", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_ApiEnabled, "Enable asynchronous block action API, with native fallback");
	Console()->Register("cl_mio_smart_block", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_SmartBlock, "27-tick native block planner, decisions every 2 ticks");
        Console()->Register("cl_mio_spawn_block", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_SpawnBlock,
                "Combat: Spawn Block — infinitely hook/hammer other tees (never our own)");
        Console()->Register("cl_mio_spawn_block_range", "i[pixels]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_SpawnBlockRange,
                "Combat: Spawn Block hook search range");
        Console()->Register("cl_mio_spawn_block_both", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_SpawnBlockBoth,
                "Combat: Spawn Block also controls the dummy tee");
	Console()->Register("cl_mio_spawn_block_freeze_reset", "i[seconds]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_SpawnBlockFreezeReset, "Respawn after 1 to 10 seconds continuously frozen");
#endif
	Console()->Register("cl_mio_auto_rehook", "i[0/1]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_AutoRehook, "Rehook the previously held tee after releasing it");
	Console()->Register("cl_mio_portal_duration", "i[ms]", CFGFLAG_CLIENT, ConMioBotsSet, &g_MioBots.m_PortalDurationMs,
		"Render: Jump Circles effect duration in milliseconds");

	// bindable toggles (+ commands get the stroke argument injected by the console,
	// so the params string must stay empty — same convention as +zz_aimbot_toggle)
	static CInputToggleOnce s_EdgeToggle = {&g_MioBots.m_EdgeBlock, false};
	Console()->Register("+mio_edge_block", "", CFGFLAG_CLIENT, ConKeyToggleOnce, &s_EdgeToggle, "MioClient: toggle Edge Block");
#ifndef CONF_MIO_FREE
        static CInputToggleOnce s_SpawnBlockToggle = {&g_MioBots.m_SpawnBlock, false};
        Console()->Register("+mio_spawn_block", "", CFGFLAG_CLIENT, ConKeyToggleOnce, &s_SpawnBlockToggle, "MioClient: toggle Spawn Block");
#endif

        Console()->Register("mio_bots_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pUserData) {
                auto *p = static_cast<CControls *>(pUserData);
                char aBuf[192];
                str_format(aBuf, sizeof(aBuf), "edge_block=%d spawn_block=%d range=%d both=%d portal_ms=%d target_main=%d target_dummy=%d",
                        g_MioBots.m_EdgeBlock, g_MioBots.m_SpawnBlock, g_MioBots.m_SpawnBlockRange, g_MioBots.m_SpawnBlockBoth,
                        g_MioBots.m_PortalDurationMs, p->m_aSpawnBlock[0].m_Target, p->m_aSpawnBlock[1].m_Target);
                p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/bots", aBuf);
		for(int Connection = 0; Connection < NUM_DUMMIES; ++Connection)
		{
			const auto &Block = p->m_aSpawnBlock[Connection];
			const auto &Rehook = p->m_aRehook[Connection];
			str_format(aBuf, sizeof(aBuf), "connection=%d tick=%d frozen-ticks=%d reset-delay=%d resets=%d rehook=%d target=%d dir=%d jump=%d hook=%d fire=%d",
				Connection, Block.m_Tick, Block.m_FrozenSince < 0 ? 0 : Block.m_Tick - Block.m_FrozenSince,
				std::clamp(g_MioBots.m_SpawnBlockFreezeReset, 1, 10), Block.m_ResetCount, Rehook.m_Active, Rehook.m_Target,
				Block.m_Input.m_Direction, Block.m_Input.m_Jump, Block.m_Input.m_Hook, Block.m_Input.m_Fire);
			p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/bots", aBuf);
		}
        for(int Slot = 1; Slot <= MIO_DUMMY_LIMIT; ++Slot)
        {
            if(p->Client()->DummyManagerState(Slot) != 2)
                continue;
            const auto &Block = Slot == p->Client()->DummyManagerActiveSlot() ? p->m_aSpawnBlock[1] : p->m_aManagedSpawnBlock[Slot - 1];
            str_format(aBuf, sizeof(aBuf), "managed-slot=%d id=%d tick=%d target=%d hook=%d fire=%d resets=%d",
                Slot, p->Client()->DummyManagerClientId(Slot), Block.m_Tick, Block.m_Target,
                Block.m_Input.m_Hook, Block.m_Input.m_Fire, Block.m_ResetCount);
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "mio/bots", aBuf);
        }
        }, this, "Report the Mio bot module state");

        if(IConfigManager *pConfigManager = Mio()->RequestInterface<IConfigManager>())
                pConfigManager->RegisterCallback(MioBotsConfigSave, this, ConfigDomain::TCLIENT);
}
