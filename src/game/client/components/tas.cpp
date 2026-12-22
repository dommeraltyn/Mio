/* (c) DDNet TAS mod. See licence.txt in the root of the distribution for more information. */
#include "tas.h"

#include "bot_local_only.h"
#include "bot_utils.h"

#include <base/io.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/net.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/client.h>
#include <engine/graphics.h>
#include <engine/keys.h>
#include <engine/map.h>
#include <engine/shared/config.h>
#include <engine/storage.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/laser.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/entities/projectile.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>

static int NormalizeReleased(int Counter)
{
	// next "released" (even) value of an input counter: never creates a press
	return (Counter + (Counter & 1)) & INPUT_STATE_MASK;
}

static bool TasFrozen(const CCharacter *pChar)
{
	return pChar && (pChar->Core()->m_FreezeEnd != 0 || pChar->m_FreezeTime > 0 || pChar->Core()->m_DeepFrozen);
}

CTas::CTas()
{
	str_copy(m_aStatus, "off");
}

CTas::~CTas() = default;

void CTas::SetStatus(const char *pText)
{
	str_copy(m_aStatus, pText);
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas", pText);
}

void CTas::Clear()
{
	m_vpKeyframes.clear();
	m_World.Clear();
	m_PreviewWorld.Clear();
	for(auto &Track : m_aTracks)
		Track = STrack();
	m_NumTracks = 0;
	m_RecordSlot = -1;
	for(auto &vPreview : m_avPreview)
		vPreview.clear();
	m_Tick = 0;
	m_TimeAcc = 0.0;
	m_Intra = 1.0f;
	m_LastTime = 0;
	m_Paused = true;
	m_HoldForward = false;
	m_HoldRewind = false;
	m_Seeking = false;
	m_FromSpawn = false;
	m_PreviewVersion = -1;
	m_LatchJump = m_LatchHook = m_LatchFire = false;
	Touch();
	m_PlayStartTick = -1;
	m_ShowRealTee = false;
	m_vUndo.clear();
	m_vRedo.clear();
	for(auto &State : m_aSavestates)
		State = SSavestate();
}

void CTas::OnReset()
{
	if(m_State == STATE_PLAYING && m_PlayDemo)
		Console()->ExecuteLine("stoprecord", IConsole::CLIENT_ID_UNSPECIFIED);
	m_PlayDemo = false;
	// the worlds point to the collision of the old map
	m_State = STATE_OFF;
	m_vpKeyframes.clear();
	m_World.Clear();
	m_PreviewWorld.Clear();
	m_RealBase.Clear();
	m_RealSim.Clear();
	for(auto &vPreview : m_avPreview)
		vPreview.clear();
	for(auto &Track : m_aTracks)
	{
		Track.m_HasCore = false;
		Track.m_Returning = false;
	}
	m_HasPendingInputs = false;
	m_HoldForward = false;
	m_HoldRewind = false;
	m_PreviewVersion = -1;
	m_LatchJump = m_LatchHook = m_LatchFire = false;
	Touch();
	str_copy(m_aStatus, "off");
}

void CTas::OnMapLoad()
{
	OnReset();
}

bool CTas::AnyUiActive() const
{
	return GameClient()->m_Menus.IsActive() || GameClient()->m_Menus.IsClickGuiActive() || GameClient()->m_GameConsole.IsActive() || GameClient()->m_Chat.IsActive();
}

bool CTas::CanPlayOnServer() const
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return false;
	// a run with the dummy needs the dummy
	for(int s = 0; s < m_NumTracks; s++)
		if(m_aTracks[s].m_Conn >= NUM_DUMMIES || (m_aTracks[s].m_Conn == 1 && !Client()->DummyConnected()))
			return false;
	return true;
}

bool CTas::WantDummy() const
{
	return g_Config.m_ClTasDummy && Client()->DummyConnected() && GameClient()->m_aLocalIds[!g_Config.m_ClDummy] >= 0;
}

int CTas::SlotOfConn(int Conn) const
{
	for(int s = 0; s < m_NumTracks; s++)
		if(m_aTracks[s].m_Conn == Conn)
			return s;
	return -1;
}

int CTas::ActiveSlot() const
{
	return m_RecordSlot >= 0 && m_RecordSlot < m_NumTracks ? m_RecordSlot : SlotOfConn(g_Config.m_ClDummy);
}

int CTas::ViewSlot() const
{
	const int Slot = ActiveSlot();
	return Slot >= 0 ? Slot : (m_NumTracks > 0 ? 0 : -1);
}

CCharacter *CTas::TasChar()
{
	return SlotChar(ViewSlot());
}

int CTas::RunLength() const
{
	int Len = 0;
	for(int s = 0; s < m_NumTracks; s++)
		Len = std::max(Len, (int)m_aTracks[s].m_vInputs.size());
	return Len;
}

int CTas::RealId(int Slot) const
{
	if(Slot < 0 || Slot >= m_NumTracks)
		return -1;
	const int Conn=m_aTracks[Slot].m_Conn;
	return Conn < NUM_DUMMIES ? GameClient()->m_aLocalIds[Conn] : Client()->DummyManagerClientId(Conn-NUM_DUMMIES+1);
}

int CTas::PlaybackDesync() const
{
	float Max = 0.0f;
	for(int s = 0; s < m_NumTracks; s++)
		Max = std::max(Max, m_aTracks[s].m_MaxDesync);
	return (int)Max;
}

int CTas::NumCorrected() const
{
	int Num = 0;
	for(int s = 0; s < m_NumTracks; s++)
		Num += m_aTracks[s].m_NumCorrected;
	return Num;
}

CNetObj_PlayerInput CTas::SentInput(int Conn) const
{
	CNetObj_PlayerInput In;
	mem_zero(&In, sizeof(In));
	if(Conn >= NUM_DUMMIES) return In;
	const int *pData = Client()->GetInput(INT_MAX, Conn ^ g_Config.m_ClDummy);
	if(pData)
		mem_copy(&In, pData, sizeof(In));
	return In;
}

CNetObj_PlayerInput CTas::NeutralFrom(const CNetObj_PlayerInput &Base) const
{
	CNetObj_PlayerInput In = Base;
	In.m_Direction = 0;
	In.m_Jump = 0;
	In.m_Hook = 0;
	In.m_Fire = NormalizeReleased(In.m_Fire);
	In.m_PlayerFlags = PLAYERFLAG_PLAYING;
	if(!In.m_TargetX && !In.m_TargetY)
		In.m_TargetX = 1;
	return In;
}

// ---------------- world ----------------

void CTas::InjectMapPickups(CGameWorld &World, vec2 Center)
{
	// the prediction world only knows the pickups that were in the snapshot (near the tee),
	// add all weapons / shields of the map so the TAS can pick them up anywhere
	const CCollision *pCollision = Collision();
	if(!pCollision)
		return;
	const int Width = pCollision->GetWidth();
	const int Height = pCollision->GetHeight();
	int NumAdded = 0;
	for(int y = 0; y < Height && NumAdded < 2000; y++)
	{
		for(int x = 0; x < Width && NumAdded < 2000; x++)
		{
			const int i = y * Width + x;
			for(int Raw : {pCollision->GetTileIndex(i), pCollision->GetFrontTileIndex(i)})
			{
				const int Index = Raw - ENTITY_OFFSET;
				int Type = -1;
				int SubType = 0;
				if(Index == ENTITY_ARMOR_1)
					Type = POWERUP_ARMOR;
				else if(Index == ENTITY_ARMOR_SHOTGUN)
					Type = POWERUP_ARMOR_SHOTGUN;
				else if(Index == ENTITY_ARMOR_GRENADE)
					Type = POWERUP_ARMOR_GRENADE;
				else if(Index == ENTITY_ARMOR_NINJA)
					Type = POWERUP_ARMOR_NINJA;
				else if(Index == ENTITY_ARMOR_LASER)
					Type = POWERUP_ARMOR_LASER;
				else if(Index == ENTITY_WEAPON_SHOTGUN)
				{
					Type = POWERUP_WEAPON;
					SubType = WEAPON_SHOTGUN;
				}
				else if(Index == ENTITY_WEAPON_GRENADE)
				{
					Type = POWERUP_WEAPON;
					SubType = WEAPON_GRENADE;
				}
				else if(Index == ENTITY_WEAPON_LASER)
				{
					Type = POWERUP_WEAPON;
					SubType = WEAPON_LASER;
				}
				else if(Index == ENTITY_POWERUP_NINJA)
				{
					Type = POWERUP_NINJA;
					SubType = WEAPON_NINJA;
				}
				if(Type < 0)
					continue;

				const vec2 Pos(x * 32.0f + 16.0f, y * 32.0f + 16.0f);
				bool Exists = false;
				for(CEntity *pEnt = World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
				{
					if(distance(pEnt->GetPos(), Pos) < 20.0f)
					{
						Exists = true;
						break;
					}
				}
				if(Exists)
					continue;

				CPickupData Data;
				Data.m_Pos = Pos;
				Data.m_Type = Type;
				Data.m_Subtype = SubType;
				Data.m_SwitchNumber = 0;
				Data.m_Flags = 0;
				World.InsertEntity(new CPickup(&World, 1000000 + NumAdded, &Data), true);
				NumAdded++;
			}
		}
	}
	(void)Center;
}

bool CTas::BeginWorld(int WantTracks)
{
	CGameWorld &Pred = GameClient()->m_RegularPredictedWorld;
	const int MainConn = g_Config.m_ClDummy;
	const int MainId = GameClient()->m_aLocalIds[MainConn];
	if(MainId < 0 || !Pred.GetCharacterById(MainId))
		return false;

	m_NumTracks = 0;
	for(auto &Track : m_aTracks)
		Track = STrack();
	auto AddTrack = [&](int Conn, int Id) {
		STrack &Track = m_aTracks[m_NumTracks++];
		Track.m_Conn = Conn;
		Track.m_Id = Id;
	};
	AddTrack(MainConn, MainId);
	if(WantTracks >= 2 && WantDummy())
	{
		const int DummyId = GameClient()->m_aLocalIds[!MainConn];
		if(Client()->DummyConnected() && DummyId >= 0 && DummyId != MainId && Pred.GetCharacterById(DummyId))
			AddTrack(!MainConn, DummyId);
	}

	if(g_Config.m_ClTasManagedDummies) for(int Manager=1; Manager<=MIO_DUMMY_LIMIT && m_NumTracks<WantTracks && m_NumTracks<MAX_TEES; ++Manager) {
		const int Id=Client()->DummyManagerClientId(Manager);
		if(Client()->DummyManagerState(Manager)!=2 || Id<0 || Id>=MAX_CLIENTS || !Pred.GetCharacterById(Id)) continue;
		bool Duplicate=false;
		for(int s=0;s<m_NumTracks;++s) Duplicate |= m_aTracks[s].m_Id==Id;
		if(!Duplicate) AddTrack(NUM_DUMMIES+Manager-1,Id);
	}
	m_RecordSlot=-1;
	auto pStart = std::make_unique<CGameWorld>();
	BotDetachedCopy(*pStart, Pred, true);
	if(g_Config.m_ClTasSolo)
	{
		// remove the other players, but never your own tees
		for(int i = 0; i < MAX_CLIENTS; i++)
		{
			bool Owned=false;
			for(int s=0;s<m_NumTracks;++s) Owned |= m_aTracks[s].m_Id==i;
			if(Owned) continue;
			if(CCharacter *pOther = pStart->GetCharacterById(i))
				pOther->Destroy();
		}
	}
	pStart->m_WorldConfig.m_PredictWeapons = true;
	pStart->m_WorldConfig.m_PredictTiles = true;
	pStart->m_WorldConfig.m_PredictEvents = false;
	if(!pStart->m_WorldConfig.m_PredictFreeze)
		pStart->m_WorldConfig.m_PredictFreeze = 1;

	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		CCharacter *pChar = pStart->GetCharacterById(Track.m_Id);
		if(!pChar)
			return false;
		if(m_HasPendingInputs && m_PendingInputs.m_aStarts[s])
		{
			const auto &Start = *m_PendingInputs.m_aStarts[s];
			auto Core = pChar->GetCore();
			Core.m_Pos = Start.m_Pos;
			Core.m_Vel = Start.m_Vel;
			Core.m_Jumped = Core.m_JumpedTotal = 0;
			Core.m_FreezeStart = Core.m_FreezeEnd = 0;
			Core.m_DeepFrozen = Core.m_LiveFrozen = false;
			pChar->SetCore(Core);
			pChar->ResetHook();
			pChar->m_Pos = pChar->m_PrevPos = pChar->m_PrevPrevPos = Start.m_Pos;
			pChar->m_FreezeTime = 0;
			pChar->m_FrozenLastTick = false;
		}
		Track.m_StartPos = pChar->Core()->m_Pos;
		Track.m_StartVel = pChar->Core()->m_Vel;
		// counters of the TAS world continue from what the server got last, so there are no fake presses
		const CNetObj_PlayerInput Sent = Track.m_Conn < NUM_DUMMIES ? SentInput(Track.m_Conn) : *pChar->LatestInput();
		Track.m_aWorldBase[0] = NormalizeReleased(Sent.m_Fire);
		Track.m_aWorldBase[1] = NormalizeReleased(Sent.m_NextWeapon);
		Track.m_aWorldBase[2] = NormalizeReleased(Sent.m_PrevWeapon);
		const CNetObj_PlayerInput User = Track.m_Conn < NUM_DUMMIES ? GameClient()->m_Controls.m_aInputData[Track.m_Conn] : CNetObj_PlayerInput{};
		Track.m_LastUserNext = User.m_NextWeapon;
		Track.m_LastUserPrev = User.m_PrevWeapon;
	}
	if(g_Config.m_ClTasMapPickups)
		InjectMapPickups(*pStart, m_aTracks[0].m_StartPos);

	m_vpKeyframes.clear();
	m_vpKeyframes.push_back(std::move(pStart));
	BotDetachedCopy(m_World, *m_vpKeyframes[0], false);

	m_Tick = 0;
	m_Paused = true;
	m_TimeAcc = 0.0;
	m_Intra = 1.0f;
	m_LastTime = 0;
	m_LastDummy = g_Config.m_ClDummy;
	Touch();
	UpdateCores(true);
	return true;
}

CNetObj_PlayerInput CTas::TrackInput(const STrack &Track, int Tick)
{
	if(Tick >= 0 && Tick < (int)Track.m_vInputs.size())
		return Track.m_vInputs[Tick];
	CNetObj_PlayerInput In;
	mem_zero(&In, sizeof(In));
	In.m_PlayerFlags = PLAYERFLAG_PLAYING;
	In.m_TargetX = 1;
	if(!Track.m_vInputs.empty())
	{
		// after the end of the track: let go of everything, keep the aim and the weapon
		In = Track.m_vInputs.back();
		In.m_Direction = 0;
		In.m_Jump = 0;
		In.m_Hook = 0;
		In.m_Fire = NormalizeReleased(In.m_Fire);
	}
	return In;
}

CNetObj_PlayerInput CTas::SampleUserInput(const CNetObj_PlayerInput &Prev, bool Consume)
{
	const int Dummy = g_Config.m_ClDummy;
	const CControls &Controls = GameClient()->m_Controls;
	const CNetObj_PlayerInput &User = Controls.m_aInputData[Dummy];
	const int Slot = ActiveSlot();

	CNetObj_PlayerInput In;
	mem_zero(&In, sizeof(In));
	In.m_PlayerFlags = PLAYERFLAG_PLAYING;
	In.m_Fire = Prev.m_Fire;
	In.m_NextWeapon = Prev.m_NextWeapon;
	In.m_PrevWeapon = Prev.m_PrevWeapon;
	In.m_WantedWeapon = Prev.m_WantedWeapon;
	In.m_TargetX = Prev.m_TargetX;
	In.m_TargetY = Prev.m_TargetY;

	if(AnyUiActive() || Slot < 0)
	{
		// menu / console / chat is open: neutral input (release fire), keep the aim
		if(In.m_Fire & 1)
			In.m_Fire = (In.m_Fire + 1) & INPUT_STATE_MASK;
	}
	else
	{
		STrack &Track = m_aTracks[Slot];
		const bool Left = Controls.m_aInputDirectionLeft[Dummy] != 0;
		const bool Right = Controls.m_aInputDirectionRight[Dummy] != 0;
		In.m_Direction = (Left && !Right) ? -1 : ((!Left && Right) ? 1 : 0);
		// m_Latch*: the key was tapped since the last TAS tick (important at slow speed,
		// otherwise a short tap between two ticks is simply lost)
		In.m_Jump = (User.m_Jump || m_LatchJump) ? 1 : 0;
		In.m_Hook = (User.m_Hook || m_LatchHook) ? 1 : 0;
		const bool FireHeld = (User.m_Fire & 1) != 0 || m_LatchFire;
		if(((Prev.m_Fire & 1) != 0) != FireHeld)
			In.m_Fire = (Prev.m_Fire + 1) & INPUT_STATE_MASK;
		if(Consume)
		{
			m_LatchJump = false;
			m_LatchHook = false;
			m_LatchFire = false;
			m_LatchLastFire = User.m_Fire;
		}

		const int NextPresses = CountInput(Track.m_LastUserNext, User.m_NextWeapon).m_Presses;
		const int PrevPresses = CountInput(Track.m_LastUserPrev, User.m_PrevWeapon).m_Presses;
		if(Consume)
		{
			Track.m_LastUserNext = User.m_NextWeapon;
			Track.m_LastUserPrev = User.m_PrevWeapon;
		}
		In.m_NextWeapon = (Prev.m_NextWeapon + 2 * NextPresses) & INPUT_STATE_MASK;
		In.m_PrevWeapon = (Prev.m_PrevWeapon + 2 * PrevPresses) & INPUT_STATE_MASK;
		In.m_WantedWeapon = User.m_WantedWeapon;

		In.m_TargetX = (int)Controls.m_aMousePos[Dummy].x;
		In.m_TargetY = (int)Controls.m_aMousePos[Dummy].y;
	}
	if(!In.m_TargetX && !In.m_TargetY)
		In.m_TargetX = 1;
	return In;
}

CNetObj_PlayerInput CTas::ToWorld(const CNetObj_PlayerInput &Norm, const int *pBase)
{
	CNetObj_PlayerInput In = Norm;
	In.m_Fire = (Norm.m_Fire + pBase[0]) & INPUT_STATE_MASK;
	In.m_NextWeapon = (Norm.m_NextWeapon + pBase[1]) & INPUT_STATE_MASK;
	In.m_PrevWeapon = (Norm.m_PrevWeapon + pBase[2]) & INPUT_STATE_MASK;
	return In;
}

void CTas::StepWorld(CGameWorld &World, int Tick, int OverrideSlot, const CNetObj_PlayerInput *pOverride)
{
	// same order as CGameClient::OnPredict: direct input (lower client id first), tick, predicted input
	if(&World == &m_World)
		Touch();
	CNetObj_PlayerInput aIn[MAX_TEES];
	CCharacter *apChar[MAX_TEES] = {nullptr, nullptr};
	int aOrder[MAX_TEES] = {};
	for(int s = 0; s < m_NumTracks; s++)
	{
		const STrack &Track = m_aTracks[s];
		aOrder[s] = s;
		aIn[s] = ToWorld(s == OverrideSlot && pOverride ? *pOverride : TrackInput(Track, Tick), Track.m_aWorldBase);
		apChar[s] = World.GetCharacterById(Track.m_Id);
	}
	std::sort(aOrder,aOrder+m_NumTracks,[&](int A,int B) { return m_aTracks[A].m_Id<m_aTracks[B].m_Id; });
	for(int i = 0; i < m_NumTracks; i++)
		if(apChar[aOrder[i]])
			apChar[aOrder[i]]->OnDirectInput(&aIn[aOrder[i]]);
	World.m_GameTick++;
	for(int s = 0; s < m_NumTracks; s++)
		if(apChar[s])
			apChar[s]->OnPredictedInput(&aIn[s]);
	World.Tick();
}

void CTas::InvalidateFrom(int Tick)
{
	// keyframe k is the state after k * KEYFRAME_INTERVAL inputs: still valid if k * KEYFRAME_INTERVAL <= Tick
	const size_t NumKeyframes = (size_t)(std::max(Tick, 0) / KEYFRAME_INTERVAL + 1);
	if(m_vpKeyframes.size() > NumKeyframes)
		m_vpKeyframes.resize(NumKeyframes);
	for(int s = 0; s < m_NumTracks; s++)
	{
		if((int)m_aTracks[s].m_vPath.size() > Tick)
			m_aTracks[s].m_vPath.resize(std::max(Tick, 0));
		if((int)m_aTracks[s].m_vFreezeContacts.size() > Tick)
			m_aTracks[s].m_vFreezeContacts.resize(std::max(Tick, 0));
	}
	Touch();
}

void CTas::WriteInput(int Slot, int Tick, const CNetObj_PlayerInput &In)
{
	// the input of this tee after Tick is replaced (the other tee keeps its track)
	STrack &Track = m_aTracks[Slot];
	if((int)Track.m_vInputs.size() > Tick)
		Track.m_vInputs.resize(Tick);
	while((int)Track.m_vInputs.size() < Tick)
		Track.m_vInputs.push_back(TrackInput(Track, (int)Track.m_vInputs.size()));
	Track.m_vInputs.push_back(In);
	Touch();
}

void CTas::ReplaceFrom(int Slot, int Tick, const std::vector<CNetObj_PlayerInput> &vInputs)
{
	if(Slot < 0 || Slot >= m_NumTracks || vInputs.empty())
		return;
	PushUndo();
	STrack &Track = m_aTracks[Slot];
	if((int)Track.m_vInputs.size() > Tick)
		Track.m_vInputs.resize(Tick);
	while((int)Track.m_vInputs.size() < Tick)
		Track.m_vInputs.push_back(TrackInput(Track, (int)Track.m_vInputs.size()));
	Track.m_vInputs.insert(Track.m_vInputs.end(), vInputs.begin(), vInputs.end());
	InvalidateFrom(Tick);
}

void CTas::PushKeyframeIfNeeded()
{
	if(m_Tick % KEYFRAME_INTERVAL != 0)
		return;
	const size_t k = m_Tick / KEYFRAME_INTERVAL;
	if(k != m_vpKeyframes.size())
		return;
	auto pCopy = std::make_unique<CGameWorld>();
	BotDetachedCopy(*pCopy, m_World, false);
	m_vpKeyframes.push_back(std::move(pCopy));
}

void CTas::UpdateCores(bool Reset)
{
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		CCharacter *pChar = SlotChar(s);
		if(!pChar)
		{
			Track.m_HasCore = false;
			continue;
		}
		Track.m_CurCore = pChar->GetCore();
		if(Reset || !Track.m_HasCore)
			Track.m_PrevCore = Track.m_CurCore;
		Track.m_CurWeapon = pChar->GetActiveWeapon();
		Track.m_HasCore = true;
	}
}

bool CTas::Advance(bool Record)
{
	const int Slot = ActiveSlot();
	CCharacter *pView = TasChar();
	if(!pView)
	{
		SetStatus("the TAS tee is dead: go back (tas_back) or restart (tas_restart)");
		return false;
	}

	if(Record && Slot >= 0)
	{
		const CNetObj_PlayerInput Prev = m_Tick > 0 ? TrackInput(m_aTracks[Slot], m_Tick - 1) : TrackInput(STrack(), 0);
		const CNetObj_PlayerInput In = SampleUserInput(Prev, true);
		// recording from the middle of the run overwrites everything of this tee after this tick
		// (tas_undo brings it back). The other tee keeps its track.
		bool Overwrite = m_Tick < (int)m_aTracks[Slot].m_vInputs.size();
		const bool Copy = m_NumTracks > 1 && g_Config.m_ClDummyCopyMoves;
		if(Copy) for(int s=0;s<m_NumTracks;++s) if(s!=Slot)
			Overwrite = Overwrite || m_Tick < (int)m_aTracks[s].m_vInputs.size();
		if(Overwrite)
			PushUndo();
		WriteInput(Slot, m_Tick, In);
		if(Copy) for(int s=0;s<m_NumTracks;++s) if(s!=Slot)
			WriteInput(s,m_Tick,In); // copy moves applies to all owned TAS tracks
        if(g_Config.m_ClTasHammerFly && Input()->KeyIsPressed(KEY_W) && !AnyUiActive()) {
            for(int s=0;s<m_NumTracks;++s) if(s!=Slot) if(auto *OtherChar=SlotChar(s)) {
                auto Hammer=TrackInput(m_aTracks[s],m_Tick-1);
                const vec2 Aim=pView->Core()->m_Pos-OtherChar->Core()->m_Pos;
                Hammer.m_TargetX=int(Aim.x); Hammer.m_TargetY=int(Aim.y);
                if(!Hammer.m_TargetX && !Hammer.m_TargetY) Hammer.m_TargetY=-1;
                Hammer.m_WantedWeapon=WEAPON_HAMMER+1;
                Hammer.m_Fire=NormalizeReleased(Hammer.m_Fire);
                if(length(Aim)<90.f && OtherChar->GetReloadTimer()==0) Hammer.m_Fire=(Hammer.m_Fire+1)&INPUT_STATE_MASK;
                Hammer.m_Hook=length(Aim)>60.f && length(Aim)<300.f;
                WriteInput(s,m_Tick,Hammer);
            }
        }
		InvalidateFrom(m_Tick);
	}
	else if(m_Tick >= RunLength())
		return false;

	for(int s = 0; s < m_NumTracks; s++)
		if(CCharacter *pChar = SlotChar(s))
			m_aTracks[s].m_PrevCore = pChar->GetCore();
	StepWorld(m_World, m_Tick);
	m_Tick++;

	bool NewFreeze = false;
	bool Died = false;
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		CCharacter *pChar = SlotChar(s);
		const vec2 Pos = pChar ? pChar->Core()->m_Pos : (Track.m_vPath.empty() ? Track.m_StartPos : Track.m_vPath.back());
		if((int)Track.m_vPath.size() >= m_Tick)
			Track.m_vPath[m_Tick - 1] = Pos;
		else
		{
			while((int)Track.m_vPath.size() < m_Tick - 1)
				Track.m_vPath.push_back(Track.m_vPath.empty() ? Track.m_StartPos : Track.m_vPath.back());
			Track.m_vPath.push_back(Pos);
		}
		if((int)Track.m_vFreezeContacts.size() < m_Tick)
			Track.m_vFreezeContacts.resize(m_Tick);
		Track.m_vFreezeContacts[m_Tick - 1] = !pChar || FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(m_World, Track.m_Id, Track.m_PrevCore.m_Pos, Pos);
		if(pChar)
		{
			Track.m_CurCore = pChar->GetCore();
			Track.m_CurWeapon = pChar->GetActiveWeapon();
			Track.m_HasCore = true;
			const bool Frozen = TasFrozen(pChar);
			if(Frozen && !Track.m_WasFrozen && (s == Slot || Slot < 0))
				NewFreeze = true;
			Track.m_WasFrozen = Frozen;
		}
		else if(Track.m_HasCore)
		{
			Track.m_HasCore = false;
			if(s == Slot || Slot < 0)
				Died = true;
		}
	}
	PushKeyframeIfNeeded();

	if(!m_Seeking && Record && g_Config.m_ClTasAutoPause && NewFreeze)
	{
		m_Paused = true;
		SetStatus("auto pause: the tee got frozen (tas_back = go back)");
	}
	if(!m_Seeking && Died)
	{
		m_Paused = true;
		SetStatus("the TAS tee died: go back (tas_back) or restart (tas_restart)");
	}
	return true;
}

// ---------------- actions ----------------

void CTas::Start()
{
	StartEx(g_Config.m_ClTasFromSpawn != 0);
}

void CTas::KillTees()
{
	GameClient()->SendKill();
	// the dummy too (SendKill already does it with cl_dummy_copy_moves)
	if(!g_Config.m_ClDummyCopyMoves && Client()->DummyConnected())
	{
		bool KillDummy = false;
		if(m_State == STATE_WAIT_SPAWN)
			KillDummy = (m_HasPendingInputs ? m_PendingNumTracks >= 2 : true) && WantDummy();
		else
			KillDummy = SlotOfConn(!g_Config.m_ClDummy) >= 0;
		if(KillDummy)
		{
			CMsgPacker MsgP(NETMSGTYPE_CL_KILL, false);
			Client()->SendMsg(!g_Config.m_ClDummy, &MsgP, MSGFLAG_VITAL);
		}
	}
}

void CTas::StartEx(bool FromSpawn)
{
	if(m_State != STATE_OFF)
		return;
	if(!BotLocalOnly::Allowed(Client()))
	{
		SetStatus("TAS: log in to rcon or use a local / LAN server");
		return;
	}
	const bool Pending = m_HasPendingInputs;
	const SInputs PendingInputs = m_PendingInputs;
	const int PendingTracks = m_PendingNumTracks;
	Clear();
	m_HasPendingInputs = Pending;
	m_PendingInputs = PendingInputs;
	m_PendingNumTracks = PendingTracks;
	m_RecordMode = true;
	if(FromSpawn)
	{
		m_State = STATE_WAIT_SPAWN;
		m_WaitStart = Client()->LocalTime();
		KillTees();
		SetStatus("waiting until the tee stands on the spawn...");
		return;
	}
	const int WantTracks = m_HasPendingInputs ? m_PendingNumTracks : (g_Config.m_ClTasManagedDummies ? MAX_TEES : (WantDummy() ? 2 : 1));
	if(!BeginWorld(WantTracks))
	{
		m_HasPendingInputs = false;
		SetStatus("no tee to control (are you spectating?)");
		return;
	}
	Activate(false);
}

void CTas::Activate(bool FromSpawn)
{
	m_State = STATE_ACTIVE;
	m_FromSpawn = FromSpawn;
	m_HoldForward = false;
	m_HoldRewind = false;
	const bool Loaded = m_HasPendingInputs;
	ApplyPendingInputs();
	// a loaded run always starts paused, a new one runs right away (unless cl_tas_start_paused 1),
	// so you can just walk around at cl_tas_speed (slow motion) without pressing anything
	SetPaused(Loaded || g_Config.m_ClTasStartPaused != 0);
	ClearLatches();
	char aTees[64] = "";
	if(m_NumTracks == 2)
		str_copy(aTees, " with your dummy (switch the tee with cl_dummy)");
	char aBuf[256];
	if(m_Paused)
		str_format(aBuf, sizeof(aBuf), "TAS started%s%s (paused): tas_pause = run at %d%%, tas_step = one tick", FromSpawn ? " on the spawn" : "", aTees, g_Config.m_ClTasSpeed);
	else
		str_format(aBuf, sizeof(aBuf), "TAS started%s%s: running at %d%% (tas_speed), tas_pause = frame by frame", FromSpawn ? " on the spawn" : "", aTees, g_Config.m_ClTasSpeed);
	SetStatus(aBuf);
}

void CTas::ClearLatches()
{
	m_LatchJump = false;
	m_LatchHook = false;
	m_LatchFire = false;
	m_LatchLastFire = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy].m_Fire;
}

void CTas::PollUserInput()
{
	// remember taps between two TAS ticks (only while the TAS runs in record mode)
	const bool Running = !m_Paused || m_HoldForward;
	const int Slot = ActiveSlot();
	if(m_State != STATE_ACTIVE || !Running || !m_RecordMode || AnyUiActive() || Slot < 0)
	{
		ClearLatches();
		return;
	}
	const CNetObj_PlayerInput &User = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
	// only a NEW press is remembered (a key that was already held in the last TAS tick is not
	// extended after you release it)
	bool PrevJump = false, PrevHook = false;
	const STrack &Track = m_aTracks[Slot];
	if(m_Tick > 0 && m_Tick - 1 < (int)Track.m_vInputs.size())
	{
		PrevJump = Track.m_vInputs[m_Tick - 1].m_Jump != 0;
		PrevHook = Track.m_vInputs[m_Tick - 1].m_Hook != 0;
	}
	if(User.m_Jump && !PrevJump)
		m_LatchJump = true;
	if(User.m_Hook && !PrevHook)
		m_LatchHook = true;
	if(CountInput(m_LatchLastFire, User.m_Fire).m_Presses > 0)
		m_LatchFire = true;
	m_LatchLastFire = User.m_Fire;
}

void CTas::UpdateDummySwitch()
{
	// cl_dummy changed: from now on the other tee is recorded
	if(m_LastDummy == g_Config.m_ClDummy)
		return;
	m_LastDummy = g_Config.m_ClDummy;
	ClearLatches();
	const int Slot = ActiveSlot();
	if(Slot >= 0)
	{
		// no fake weapon switches from the keys of the other tee
		const CNetObj_PlayerInput &User = GameClient()->m_Controls.m_aInputData[g_Config.m_ClDummy];
		m_aTracks[Slot].m_LastUserNext = User.m_NextWeapon;
		m_aTracks[Slot].m_LastUserPrev = User.m_PrevWeapon;
	}
	m_PreviewVersion = -1;
	Touch();
	if(m_State == STATE_ACTIVE)
	{
		if(Slot < 0)
			SetStatus("this tee is not part of the TAS (start the TAS with the dummy connected and cl_tas_dummy 1)");
		else
		{
			char aBuf[160];
			str_format(aBuf, sizeof(aBuf), "now recording: %s (%d ticks in its track)", m_aTracks[Slot].m_Conn ? "DUMMY" : "MAIN TEE", (int)m_aTracks[Slot].m_vInputs.size());
			SetStatus(aBuf);
		}
	}
}

void CTas::Stop()
{
	if(m_State == STATE_OFF)
		return;
	if(m_State == STATE_PLAYING || m_State == STATE_PLAY_WAIT)
		StopPlayback("stopped");
	m_State = STATE_OFF;
	// keep the inputs so the run can still be saved with tas_save
	m_vpKeyframes.clear();
	m_World.Clear();
	m_PreviewWorld.Clear();
	for(auto &vPreview : m_avPreview)
		vPreview.clear();
	for(auto &Track : m_aTracks)
		Track.m_HasCore = false;
	m_HoldForward = false;
	m_HoldRewind = false;
	m_HasPendingInputs = false;
	SyncUserCounters();
	SetStatus("TAS stopped");
}

void CTas::Toggle()
{
	if(m_State == STATE_OFF)
		Start();
	else
		Stop();
}

void CTas::SetPaused(bool Paused)
{
	m_ShowRealTee = false;
	if(m_State != STATE_ACTIVE)
		return;
	m_Paused = Paused;
	m_TimeAcc = 0.0;
	m_LastTime = time_get();
}

void CTas::Step(int Ticks)
{
	if(m_State != STATE_ACTIVE)
		return;
	m_Paused = true;
	for(int i = 0; i < Ticks; i++)
	{
		if(!Advance(m_RecordMode))
		{
			if(TasChar())
				SetStatus(m_RecordMode ? "this tee is not part of the TAS - switch back with cl_dummy" : "end of the recording: switch to record mode (tas_mode) to continue");
			break;
		}
	}
	m_Intra = 1.0f;
	m_TimeAcc = 0.0;
}

void CTas::Back(int Ticks)
{
	if(m_State != STATE_ACTIVE)
		return;
	m_Paused = true;
	Goto(m_Tick - Ticks);
}

void CTas::Goto(int Tick)
{
	m_ShowRealTee = false;
	if(m_State != STATE_ACTIVE || m_vpKeyframes.empty())
		return;
	Tick = std::clamp(Tick, 0, RunLength());
	const int k = std::min(Tick / (int)KEYFRAME_INTERVAL, (int)m_vpKeyframes.size() - 1);
	if(!(k * KEYFRAME_INTERVAL <= m_Tick && m_Tick <= Tick))
	{
		// go back to the keyframe (otherwise just simulate forward from the current state)
		BotDetachedCopy(m_World, *m_vpKeyframes[k], false);
		Touch();
		m_Tick = k * KEYFRAME_INTERVAL;
		for(auto &Track : m_aTracks)
			Track.m_HasCore = false;
		UpdateCores(true);
	}
	m_Seeking = true;
	while(m_Tick < Tick)
		if(!Advance(false))
			break;
	m_Seeking = false;
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		CCharacter *pChar = SlotChar(s);
		Track.m_WasFrozen = TasFrozen(pChar);
		Track.m_PrevCore = Track.m_CurCore;
	}
	UpdateCores(false);
	m_Intra = 1.0f;
	m_TimeAcc = 0.0;
}

void CTas::SetRecordMode(bool Record)
{
	m_RecordMode = Record;
	Touch();
	ClearLatches();
	SetStatus(Record ? "record mode: stepping records your keys (overwrites the input of this tee after the current tick)" : "replay mode: stepping plays the recorded input");
}

void CTas::ClearFromHere(bool AllTees)
{
	if(m_State != STATE_ACTIVE)
		return;
	const int Active = ActiveSlot();
	bool Any = false;
	for(int s = 0; s < m_NumTracks; s++)
		if((AllTees || s == Active) && m_Tick < (int)m_aTracks[s].m_vInputs.size())
			Any = true;
	if(!Any)
	{
		SetStatus("nothing to remove after this tick");
		return;
	}
	PushUndo();
	for(int s = 0; s < m_NumTracks; s++)
		if((AllTees || s == Active) && m_Tick < (int)m_aTracks[s].m_vInputs.size())
			m_aTracks[s].m_vInputs.resize(m_Tick);
	InvalidateFrom(m_Tick);
	SetStatus(AllTees ? "removed the input of all tees after the current tick (tas_undo brings it back)" : "removed the input of this tee after the current tick (tas_undo brings it back)");
}

void CTas::SaveState(int Slot)
{
	if(m_State != STATE_ACTIVE || Slot < 0 || Slot >= MAX_SAVESTATES)
		return;
	SSavestate &State = m_aSavestates[Slot];
	State.m_Used = true;
	State.m_Tick = m_Tick;
	for(int s = 0; s < MAX_TEES; s++)
	{
		const std::vector<CNetObj_PlayerInput> &vInputs = m_aTracks[s].m_vInputs;
		State.m_Inputs.m_avInputs[s].assign(vInputs.begin(), vInputs.begin() + std::min(m_Tick, (int)vInputs.size()));
	}
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "savestate %d: tick %d", Slot + 1, m_Tick);
	SetStatus(aBuf);
}

static int FirstDiff(const std::vector<CNetObj_PlayerInput> &A, const std::vector<CNetObj_PlayerInput> &B)
{
	int Diff = 0;
	const int Common = std::min((int)A.size(), (int)B.size());
	while(Diff < Common && mem_comp(&A[Diff], &B[Diff], sizeof(CNetObj_PlayerInput)) == 0)
		Diff++;
	return Diff;
}

void CTas::LoadState(int Slot)
{
	if(m_State != STATE_ACTIVE || !HasSavestate(Slot))
		return;
	const SSavestate &State = m_aSavestates[Slot];
	// first tick where the current input differs from the savestate
	int Diff = INT_MAX;
	bool SamePrefix = true;
	bool SameSize = true;
	for(int s = 0; s < m_NumTracks; s++)
	{
		const int d = FirstDiff(m_aTracks[s].m_vInputs, State.m_Inputs.m_avInputs[s]);
		Diff = std::min(Diff, d);
		if(d < (int)State.m_Inputs.m_avInputs[s].size())
			SamePrefix = false;
		if(m_aTracks[s].m_vInputs.size() != State.m_Inputs.m_avInputs[s].size())
			SameSize = false;
	}
	if(Diff == INT_MAX)
		Diff = 0;
	if(m_RecordMode || !SamePrefix)
	{
		// record mode: the run continues from the savestate (like in other TAS tools)
		if(!SameSize || !SamePrefix)
			PushUndo();
		for(int s = 0; s < m_NumTracks; s++)
			m_aTracks[s].m_vInputs = State.m_Inputs.m_avInputs[s];
	}
	InvalidateFrom(Diff);
	// force a restart from the last valid keyframe
	m_Tick = RunLength() + 1;
	Goto(std::min(State.m_Tick, RunLength()));
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "loaded savestate %d: tick %d", Slot + 1, State.m_Tick);
	SetStatus(aBuf);
	m_Paused = true;
}

void CTas::ApplyPendingInputs()
{
	if(!m_HasPendingInputs)
		return;
	m_HasPendingInputs = false;
	for(int s = 0; s < m_NumTracks; s++)
		m_aTracks[s].m_vInputs = m_PendingInputs.m_avInputs[s];
	if(m_PendingNumTracks > m_NumTracks)
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas", "warning: the run was recorded with a dummy - connect the dummy and load it again to play the dummy track too");
	m_PendingInputs = SInputs();
	m_RecordMode = false;
	Touch();
	// simulate the whole run once (builds the path and the keyframes), then go back to the start
	Goto(RunLength());
	Goto(0);
	m_Paused = true;
}

static void TasFilePath(const char *pMap, const char *pName, char *pBuf, int BufSize)
{
	char aName[64];
	str_copy(aName, pName[0] ? pName : "run");
	str_sanitize_filename(aName);
	char aMap[128];
	str_copy(aMap, pMap);
	str_sanitize_filename(aMap);
	str_format(pBuf, BufSize, "tas/%s_%s.tas", aMap, aName);
}

bool CTas::SaveFile(const char *pName)
{
	if(RunLength() == 0)
	{
		SetStatus("nothing to save");
		return false;
	}
	char aPath[IO_MAX_PATH_LENGTH];
	TasFilePath(GameClient()->Map()->BaseName(), pName, aPath, sizeof(aPath));
	Storage()->CreateFolder("tas", IStorage::TYPE_SAVE);
	IOHANDLE File = Storage()->OpenFile(aPath, IOFLAG_WRITE, IStorage::TYPE_SAVE);
	if(!File)
	{
		SetStatus("could not open the file for writing");
		return false;
	}
	char aLine[256];
	auto WriteLine = [&](const char *pLine) {
		io_write(File, pLine, str_length(pLine));
		io_write_newline(File);
	};
	// version 2: "tee" 0 = the tee you controlled when the TAS started, 1 = the other one (dummy)
	WriteLine("ddnet_tas 2");
	str_format(aLine, sizeof(aLine), "map %s", GameClient()->Map()->BaseName());
	WriteLine(aLine);
	str_format(aLine, sizeof(aLine), "spawn %d", m_FromSpawn ? 1 : 0);
	WriteLine(aLine);
	str_format(aLine, sizeof(aLine), "tees %d", m_NumTracks);
	WriteLine(aLine);
	for(int s = 0; s < m_NumTracks; s++)
	{
		const auto &Track = m_aTracks[s];
		str_format(aLine, sizeof(aLine), "start %d %.9g %.9g %.9g %.9g", s, Track.m_StartPos.x, Track.m_StartPos.y, Track.m_StartVel.x, Track.m_StartVel.y);
		WriteLine(aLine);
		str_format(aLine, sizeof(aLine), "ticks %d %d", s, (int)m_aTracks[s].m_vInputs.size());
		WriteLine(aLine);
	}
	WriteLine("# tee direction jump hook fire target_x target_y wanted_weapon next_weapon prev_weapon");
	for(int s = 0; s < m_NumTracks; s++)
	{
		for(const CNetObj_PlayerInput &In : m_aTracks[s].m_vInputs)
		{
			str_format(aLine, sizeof(aLine), "%d %d %d %d %d %d %d %d %d %d", s, In.m_Direction, In.m_Jump, In.m_Hook, In.m_Fire, In.m_TargetX, In.m_TargetY, In.m_WantedWeapon, In.m_NextWeapon, In.m_PrevWeapon);
			WriteLine(aLine);
		}
	}
	io_close(File);
	char aBuf[IO_MAX_PATH_LENGTH + 64];
	str_format(aBuf, sizeof(aBuf), "saved %d ticks%s to %s", RunLength(), m_NumTracks == 2 ? " (2 tees)" : "", aPath);
	SetStatus(aBuf);
	return true;
}

bool CTas::LoadFile(const char *pName)
{
	char aPath[IO_MAX_PATH_LENGTH];
	TasFilePath(GameClient()->Map()->BaseName(), pName, aPath, sizeof(aPath));
	char *pText = Storage()->ReadFileStr(aPath, IStorage::TYPE_SAVE);
	if(!pText)
	{
		char aBuf[IO_MAX_PATH_LENGTH + 64];
		str_format(aBuf, sizeof(aBuf), "could not read %s", aPath);
		SetStatus(aBuf);
		return false;
	}

	SInputs Inputs;
	int NumTees = 1;
	bool Spawn = true;
	bool Valid = false;
	int Version = 1;
	char aMap[128] = "";
	char *pLine = pText;
	auto MakeInput = [](const int *a) {
		CNetObj_PlayerInput In;
		mem_zero(&In, sizeof(In));
		In.m_Direction = std::clamp(a[0], -1, 1);
		In.m_Jump = a[1] ? 1 : 0;
		In.m_Hook = a[2] ? 1 : 0;
		In.m_Fire = a[3] & INPUT_STATE_MASK;
		In.m_TargetX = a[4];
		In.m_TargetY = a[5];
		if(!In.m_TargetX && !In.m_TargetY)
			In.m_TargetX = 1;
		In.m_WantedWeapon = a[6];
		In.m_NextWeapon = a[7] & INPUT_STATE_MASK;
		In.m_PrevWeapon = a[8] & INPUT_STATE_MASK;
		In.m_PlayerFlags = PLAYERFLAG_PLAYING;
		return In;
	};
	while(pLine && *pLine)
	{
		char *pEnd = pLine;
		while(*pEnd && *pEnd != '\n')
			pEnd++;
		const bool Last = *pEnd == '\0';
		*pEnd = '\0';
		if(pEnd > pLine && pEnd[-1] == '\r')
			pEnd[-1] = '\0';

		int a[10];
		int Value;
		if(str_startswith(pLine, "ddnet_tas"))
		{
			Valid = true;
			if(std::sscanf(pLine, "ddnet_tas %d", &Value) == 1)
				Version = Value;
		}
		else if(str_startswith(pLine, "map "))
			str_copy(aMap, pLine + 4);
		else if(std::sscanf(pLine, "spawn %d", &Value) == 1)
			Spawn = Value != 0;
		else if(std::sscanf(pLine, "tees %d", &Value) == 1)
			NumTees = std::clamp(Value, 1, (int)MAX_TEES);
		else if(str_startswith(pLine, "start "))
		{
			int Slot;
			SFileStart Start{vec2(0, 0), vec2(0, 0)};
			const int Fields = std::sscanf(pLine, "start %d %f %f %f %f", &Slot, &Start.m_Pos.x, &Start.m_Pos.y, &Start.m_Vel.x, &Start.m_Vel.y);
			if((Fields == 3 || Fields == 5) && Slot >= 0 && Slot < MAX_TEES &&
				std::isfinite(Start.m_Vel.x) && std::isfinite(Start.m_Vel.y) &&
				Start.m_Pos.x >= -200.0f * 32.0f && Start.m_Pos.x <= (Collision()->GetWidth() + 200.0f) * 32.0f &&
				Start.m_Pos.y >= -200.0f * 32.0f && Start.m_Pos.y <= (Collision()->GetHeight() + 200.0f) * 32.0f)
				Inputs.m_aStarts[Slot] = Start;
		}
		else if(pLine[0] == '#' || str_startswith(pLine, "ticks"))
		{
		}
		else if(Version >= 2 && std::sscanf(pLine, "%d %d %d %d %d %d %d %d %d %d", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &a[8], &a[9]) == 10)
		{
			if(a[0] >= 0 && a[0] < MAX_TEES)
				Inputs.m_avInputs[a[0]].push_back(MakeInput(a + 1));
		}
		else if(Version < 2 && std::sscanf(pLine, "%d %d %d %d %d %d %d %d %d", &a[0], &a[1], &a[2], &a[3], &a[4], &a[5], &a[6], &a[7], &a[8]) == 9)
			Inputs.m_avInputs[0].push_back(MakeInput(a));
		pLine = Last ? nullptr : pEnd + 1;
	}
	free(pText);

	for(int s=0;s<MAX_TEES;++s) if(!Inputs.m_avInputs[s].empty()) NumTees=std::max(NumTees,s+1);
	if(!Valid || (Inputs.m_avInputs[0].empty() && Inputs.m_avInputs[1].empty()))
	{
		SetStatus("not a TAS file or empty");
		return false;
	}
	if(aMap[0] && str_comp(aMap, GameClient()->Map()->BaseName()) != 0)
	{
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas", "warning: the file was recorded on another map");
		for(auto &Start : Inputs.m_aStarts)
			Start.reset();
	}
	if(NumTees >= 2 && !WantDummy())
		Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas", "warning: the run has a dummy track, but no dummy is connected (or cl_tas_dummy 0): only your tee is loaded");

	if(m_State != STATE_OFF)
		Stop();
	m_PendingInputs = Inputs;
	m_PendingNumTracks = NumTees;
	m_HasPendingInputs = true;
	const bool WaitForSpawn = Spawn && !Inputs.m_aStarts[0];
	StartEx(WaitForSpawn);
	if(m_State == STATE_OFF)
	{
		m_HasPendingInputs = false;
		return false;
	}
	m_FromSpawn = Spawn;
	char aBuf[IO_MAX_PATH_LENGTH + 64];
	str_format(aBuf, sizeof(aBuf), "loaded %d ticks%s from %s%s", (int)std::max(Inputs.m_avInputs[0].size(), Inputs.m_avInputs[1].size()), NumTees == 2 ? " (2 tees)" : "", aPath, WaitForSpawn ? " (waiting for the spawn)" : "");
	SetStatus(aBuf);
	return true;
}

void CTas::PlayOnServer()
{
	if(!BotLocalOnly::Allowed(Client()))
	{
		SetStatus("TAS playback: log in to rcon or use a local / LAN server");
		return;
	}
	if(m_State != STATE_ACTIVE)
	{
		SetStatus("start the TAS first");
		return;
	}
	if(RunLength() == 0)
	{
		SetStatus("nothing recorded yet");
		return;
	}
	if(!CanPlayOnServer())
	{
		SetStatus(Client()->State() == IClient::STATE_ONLINE ? "Manager tracks are local TAS only; use a main/dummy run for server playback" : "playback needs a connection to a server (connect to one first)");
		return;
	}
	for(int s = 0; s < m_NumTracks; s++)
	{
		if(RealId(s) < 0)
		{
			SetStatus("playback: one of your tees is missing (dummy disconnected?)");
			return;
		}
	}
	if(!m_vpKeyframes.empty())
		for(int s = 0; s < m_NumTracks; ++s)
		{
			auto *pStart = m_vpKeyframes.front()->GetCharacterById(m_aTracks[s].m_Id);
			if(pStart && (length(pStart->Core()->m_Vel) > .05f || !pStart->IsGrounded() || pStart->Core()->m_HookState > HOOK_IDLE))
			{
				SetStatus("replay needs the recorded initial motion; start a server run from a stationary grounded tee");
				return;
			}
		}
	SaveFile("autosave");
	{
		// the whole path is needed for the desync display and the correction
		const int Cur = m_Tick;
		Goto(RunLength());
		Goto(Cur);
	}
	m_State = STATE_PLAY_WAIT;
	m_WaitStart = Client()->LocalTime();
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		Track.m_RestSinceTick = -1;
		Track.m_MaxDesync = 0.0f;
		Track.m_CurDesync = 0.0f;
		Track.m_CurOffset = 0.0f;
		Track.m_NumCorrected = 0;
		Track.m_CachedPlayIndex = -1;
		Track.m_Returning = false;
		Track.m_HasCore = false;
		Track.m_AtRest = false;
		Track.m_StartDist = -1.0f;
	}
	m_KillRetries = 0;
	m_UserMoved = false;
	// started on the spawn: kill the tees so they respawn on the run's start position.
	// started in place (no 'Start from spawn'): no kill, just stand still where the TAS began
	if(m_FromSpawn)
	{
		KillTees();
		SetStatus("playback: waiting until the tee stands on the spawn...");
	}
	else
		SetStatus(m_NumTracks == 2 ? "playback: put both tees on their start spots (yellow circles) and stand still, the run starts by itself" : "playback: walk to the start spot (yellow circle) and stand still, the run starts by itself");
}

void CTas::SyncUserCounters()
{
	// after the TAS sent its own fire / weapon counters: continue from them, otherwise the server
	// sees the counter jump back (= fake presses)
	for(int Conn = 0; Conn < NUM_DUMMIES; Conn++)
	{
		if(Conn == 1 && !Client()->DummyConnected())
			continue;
		const CNetObj_PlayerInput Sent = SentInput(Conn);
		CNetObj_PlayerInput &User = GameClient()->m_Controls.m_aInputData[Conn];
		User.m_Fire = (NormalizeReleased(Sent.m_Fire) + (User.m_Fire & 1)) & INPUT_STATE_MASK; // a held fire key stays held
		User.m_NextWeapon = Sent.m_NextWeapon;
		User.m_PrevWeapon = Sent.m_PrevWeapon;
		if(Conn != g_Config.m_ClDummy)
		{
			GameClient()->m_DummyInput.m_Fire = NormalizeReleased(Sent.m_Fire);
			GameClient()->m_DummyInput.m_NextWeapon = Sent.m_NextWeapon;
			GameClient()->m_DummyInput.m_PrevWeapon = Sent.m_PrevWeapon;
		}
	}
}

void CTas::StopPlayback(const char *pReason)
{
	if(m_State != STATE_PLAYING && m_State != STATE_PLAY_WAIT)
		return;
	if(m_PlayDemo)
		Console()->ExecuteLine("stoprecord", IConsole::CLIENT_ID_UNSPECIFIED);
	m_PlayDemo = false;
	m_State = STATE_ACTIVE;
	m_Paused = true;
	for(auto &Track : m_aTracks)
	{
		Track.m_Returning = false;
		Track.m_EmergencyStop = false;
		Track.m_StopStableTicks = 0;
	}
	if(str_comp(pReason, "finished") == 0)
		Goto(RunLength());
	// A completed/stopped server run must not snap the displayed tee back to
	// the old preview frame. An explicit seek/edit restores TAS preview mode.
	m_ShowRealTee = true;
	UpdateCores(true);
	SyncUserCounters();
	char aBuf[192];
	str_format(aBuf, sizeof(aBuf), "playback %s (max desync %d px, %d ticks corrected)", pReason, PlaybackDesync(), NumCorrected());
	SetStatus(aBuf);
}

// ---------------- undo / redo ----------------

CTas::SInputs CTas::CurrentInputs() const
{
	SInputs Inputs;
	for(int s = 0; s < m_NumTracks; s++)
		Inputs.m_avInputs[s] = m_aTracks[s].m_vInputs;
	return Inputs;
}

void CTas::PushUndo()
{
	m_vUndo.push_back(CurrentInputs());
	if(m_vUndo.size() > 64)
		m_vUndo.erase(m_vUndo.begin());
	m_vRedo.clear();
}

void CTas::RestoreInputs(SInputs &&Inputs)
{
	int Diff = INT_MAX;
	for(int s = 0; s < m_NumTracks; s++)
		Diff = std::min(Diff, FirstDiff(m_aTracks[s].m_vInputs, Inputs.m_avInputs[s]));
	if(Diff == INT_MAX)
		Diff = 0;
	for(int s = 0; s < m_NumTracks; s++)
		m_aTracks[s].m_vInputs = std::move(Inputs.m_avInputs[s]);
	const int Target = std::min(m_Tick, RunLength());
	InvalidateFrom(Diff);
	// force a restart from the last valid keyframe, then rebuild the path of the whole run
	m_Tick = RunLength() + 1;
	Goto(RunLength());
	Goto(Target);
	m_Paused = true;
}

void CTas::Undo()
{
	if(m_State != STATE_ACTIVE)
		return;
	if(m_vUndo.empty())
	{
		SetStatus("nothing to undo");
		return;
	}
	m_vRedo.push_back(CurrentInputs());
	SInputs Prev = std::move(m_vUndo.back());
	m_vUndo.pop_back();
	RestoreInputs(std::move(Prev));
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "undo: %d ticks recorded (%d more undo steps)", RunLength(), (int)m_vUndo.size());
	SetStatus(aBuf);
}

void CTas::Redo()
{
	if(m_State != STATE_ACTIVE)
		return;
	if(m_vRedo.empty())
	{
		SetStatus("nothing to redo");
		return;
	}
	m_vUndo.push_back(CurrentInputs());
	SInputs Next = std::move(m_vRedo.back());
	m_vRedo.pop_back();
	RestoreInputs(std::move(Next));
	char aBuf[128];
	str_format(aBuf, sizeof(aBuf), "redo: %d ticks recorded", RunLength());
	SetStatus(aBuf);
}

// ---------------- playback helpers (real tees) ----------------

vec2 CTas::RecPosBefore(const STrack &Track, int Index) const
{
	if(Index <= 0 || Track.m_vPath.empty())
		return Track.m_StartPos;
	return Track.m_vPath[std::min(Index - 1, (int)Track.m_vPath.size() - 1)];
}

bool CTas::PrepareRealBase(int Id)
{
	CGameWorld &Pred = GameClient()->m_RegularPredictedWorld;
	CCharacter *pReal = Pred.GetCharacterById(Id);
	if(!pReal)
		return false;
	const vec2 Pos = pReal->Core()->m_Pos;
	BotDetachedCopy(m_RealBase, Pred, true);
	for(int i = 0; i < MAX_CLIENTS; i++)
		if(i != Id)
			if(CCharacter *pOther = m_RealBase.GetCharacterById(i))
				if(distance(pOther->Core()->m_Pos, Pos) > 800.0f)
					pOther->Destroy();
	// Keep projectiles, pickups and lasers: removing them changes replay physics.
	m_RealBase.m_WorldConfig.m_PredictWeapons = true;
	m_RealBase.m_WorldConfig.m_PredictTiles = true;
	m_RealBase.m_WorldConfig.m_PredictEvents = false;
	if(!m_RealBase.m_WorldConfig.m_PredictFreeze)
		m_RealBase.m_WorldConfig.m_PredictFreeze = 1;
	return m_RealBase.GetCharacterById(Id) != nullptr;
}

void CTas::StepReal(CGameWorld &World, const int *pIds, const CNetObj_PlayerInput *pInputs, int Num)
{
	CNetObj_PlayerInput aCopy[MAX_TEES];
	CCharacter *apChar[MAX_TEES] = {nullptr, nullptr};
	int aOrder[MAX_TEES] = {};
	Num = std::min(Num, (int)MAX_TEES);
	for(int i = 0; i < Num; i++)
	{
		aOrder[i] = i;
		aCopy[i] = pInputs[i];
		apChar[i] = pIds[i] >= 0 ? World.GetCharacterById(pIds[i]) : nullptr;
	}
	std::sort(aOrder,aOrder+Num,[&](int A,int B) { return pIds[A]<pIds[B]; });
	for(int i = 0; i < Num; i++)
		if(apChar[aOrder[i]])
			apChar[aOrder[i]]->OnDirectInput(&aCopy[aOrder[i]]);
	World.m_GameTick++;
	for(int i = 0; i < Num; i++)
		if(apChar[i])
			apChar[i]->OnPredictedInput(&aCopy[i]);
	World.Tick();
}

bool CTas::ReturnInput(int Slot, CNetObj_PlayerInput *pInput)
{
	// the tee does not stand on the start spot: walk / jump back there. Model predictive control:
	// every tick a few "walk n ticks, then let go" plans are simulated with the real physics and the
	// first input of the plan that stops closest to the start spot is used
	STrack &Track = m_aTracks[Slot];
	Track.m_Returning = false;
	if(!g_Config.m_ClTasAutoReturn || !GameClient()->Predict() || Client()->LocalTime() - m_WaitStart < 1.0f)
		return false;
	const int Id = RealId(Slot);
	if(Id < 0)
		return false;
	CCharacter *pReal = GameClient()->m_RegularPredictedWorld.GetCharacterById(Id);
	if(!pReal)
		return false;
	const vec2 StartPos = Track.m_StartPos;
	const vec2 Pos = pReal->Core()->m_Pos;
	const vec2 Vel = pReal->Core()->m_Vel;
	const float Dist = distance(Pos, StartPos);
	// mode 1: only the last pixels (you walk there yourself), mode 2: all the way
	if(Dist > (g_Config.m_ClTasAutoReturn >= 2 ? 40.0f * 32.0f : 3.0f * 32.0f))
		return false;

	const CNetObj_PlayerInput Neutral = NeutralFrom(*pInput);
	const float Tolerance = std::max((float)g_Config.m_ClTasStartTolerance, 0.01f);
	if(Dist <= Tolerance && length(Vel) < 0.01f && pReal->IsGrounded())
	{
		*pInput = Neutral;
		return true;
	}
	if(!PrepareRealBase(Id))
		return false;
	Track.m_Returning = true;

	struct SCand
	{
		int m_Dir;
		int m_Ticks;
		bool m_Jump;
	};
	std::vector<SCand> vCands;
	const int Toward = StartPos.x > Pos.x ? 1 : -1;
	vCands.push_back({0, 0, false}); // just stop
	const bool NeedJump = StartPos.y < Pos.y - 12.f ||
			      (std::abs(StartPos.x - Pos.x) > 24.f && Collision()->CheckPoint(Pos + vec2(Toward * 28.f, 10.f)));
	if(Dist > 96.0f)
	{
		for(int n : {60, 30, 15})
		{
			vCands.push_back({Toward, n, false});
			if(NeedJump)
				vCands.push_back({Toward, n, true});
		}
	}
	else
	{
		for(int n = 1; n <= 20; n++)
			vCands.push_back({Toward, n, false});
		for(int n : {24, 28, 34})
			vCands.push_back({Toward, n, false});
		for(int n = 1; n <= 8; n++)
			vCands.push_back({-Toward, n, false});
	}
	if(NeedJump)
	{
		vCands.push_back({0, 0, true});
		for(int n = 2; n <= 30; n += 4)
			if(NeedJump)
				vCands.push_back({Toward, n, true});
	}

	const int Horizon = 60;
	const int64_t Start = BotNow();
	const int64_t Budget = BotFreq() * 3 / 1000;
	float BestCost = 1e9f;
	SCand Best = {0, 0, false};
	for(size_t c = 0; c < vCands.size(); c++)
	{
		if(c > 3 && BotNow() - Start > Budget)
			break;
		const SCand &Cand = vCands[c];
		BotDetachedCopy(m_RealSim, m_RealBase, false);
		float Cost = 0.0f;
		int RestTicks = 0;
		vec2 SimPos = Pos;
		vec2 SimVel = Vel;
		bool Grounded = true;
		for(int t = 0; t < Horizon; t++)
		{
			CNetObj_PlayerInput In = Neutral;
			if(t < Cand.m_Ticks)
				In.m_Direction = Cand.m_Dir;
			In.m_Jump = (Cand.m_Jump && t == 0) ? 1 : 0;
			StepReal(m_RealSim, &Id, &In, 1);
			CCharacter *pSim = m_RealSim.GetCharacterById(Id);
			if(!pSim || pSim->m_FreezeTime > 0 || pSim->Core()->m_DeepFrozen)
			{
				Cost = 1e8f;
				break;
			}
			SimPos = pSim->Core()->m_Pos;
			SimVel = pSim->Core()->m_Vel;
			Grounded = pSim->IsGrounded();
			if(t >= Cand.m_Ticks && Grounded && length(SimVel) < 0.01f)
			{
				if(++RestTicks >= 2)
					break;
			}
			else
				RestTicks = 0;
		}
		if(Cost < 1e7f)
			Cost = distance(SimPos, StartPos) + length(SimVel) * 6.0f + (Grounded ? 0.0f : 20.0f) + Cand.m_Ticks * 0.01f + (Cand.m_Jump ? 0.5f : 0.0f);
		if(Cost < BestCost)
		{
			BestCost = Cost;
			Best = Cand;
		}
	}

	*pInput = Neutral;
	pInput->m_Direction = Best.m_Ticks > 0 ? Best.m_Dir : 0;
	pInput->m_Jump = Best.m_Jump ? 1 : 0;
	return true;
}

void CTas::CorrectInput(int Slot, int Index, CNetObj_PlayerInput *pInput)
{
	// the real tee is a bit off the recorded path (start spot not exact, lag, other players, ...):
	//  1. the hook is aimed at the same world point as in the recording (not the same angle)
	//  2. the walk direction of this tick is changed if that brings the tee back onto the path
	STrack &Track = m_aTracks[Slot];
	Track.m_CurOffset = 0.0f;
	if(!g_Config.m_ClTasCorrect || !GameClient()->Predict() || Track.m_vPath.empty() || Index >= (int)Track.m_vInputs.size())
		return;
	const int Id = RealId(Slot);
	if(Id < 0)
		return;
	CCharacter *pReal = GameClient()->m_RegularPredictedWorld.GetCharacterById(Id);
	if(!pReal || pReal->m_FreezeTime > 0)
		return;
	vec2 Pos = pReal->Core()->m_Pos;
	const int BeforeTick = m_PlayStartTick + Index - 1;
	auto &Pred = GameClient()->m_RegularPredictedWorld;
	// Snapshot-driven sends may repeat a tick after prediction already applied
	// its command. Never compare an after-tick position to a before-tick path.
	if(Pred.m_GameTick > BeforeTick)
		return;
	bool Prepared = false;
	if(Pred.m_GameTick < BeforeTick)
	{
		// The prediction world can briefly lag behind input sends. Keep the
		// recorded input when there isn't a recent enough base for correction.
		if(BeforeTick - Pred.m_GameTick > 8)
			return;
		if(!PrepareRealBase(Id))
			return;
		Prepared = true;
		int Ids[MAX_TEES];
		CNetObj_PlayerInput Inputs[MAX_TEES];
		for(int s = 0; s < m_NumTracks; ++s)
			Ids[s] = RealId(s);
		while(m_RealBase.m_GameTick < BeforeTick)
		{
			const int Tick = m_RealBase.m_GameTick + 1;
			for(int s = 0; s < m_NumTracks; ++s)
			{
				const auto *pSent = reinterpret_cast<const CNetObj_PlayerInput *>(Client()->GetInput(Tick, m_aTracks[s].m_Conn != g_Config.m_ClDummy));
				Inputs[s] = pSent ? *pSent : NeutralFrom(SentInput(m_aTracks[s].m_Conn));
			}
			StepReal(m_RealBase, Ids, Inputs, m_NumTracks);
		}
		pReal = m_RealBase.GetCharacterById(Id);
		if(!pReal)
			return;
		Pos = pReal->Core()->m_Pos;
	}
	Track.m_CurOffset = distance(Pos, RecPosBefore(Track, Index));
	if(Track.m_CurOffset > 64.f)
	{
		StopPlayback("stopped: route diverged; braking to a safe stop");
		Track.m_EmergencyStop = true;
		SafeStopInput(Slot, pInput);
		return;
	}

	const float HookLength = GameClient()->m_aTuning[std::min(Track.m_Conn,NUM_DUMMIES-1)].m_HookLength;
	auto Anchor = [&](CNetObj_PlayerInput &In, int Idx, vec2 From) {
		const bool Press = In.m_Hook && (Idx == 0 || !TrackInput(Track, Idx - 1).m_Hook);
		if(!Press)
			return;
		const vec2 Rec = RecPosBefore(Track, Idx);
		if(distance(Rec, From) < 0.25f)
			return;
		const vec2 Aim((float)In.m_TargetX, (float)In.m_TargetY);
		if(length(Aim) < 1.0f)
			return;
		// the point the recorded hook went for: the first wall on the recorded ray (or its end)
		const vec2 Dir = normalize(Aim);
		vec2 Point = Rec + Dir * HookLength;
		vec2 Col;
		if(Collision()->IntersectLineTeleHook(Rec, Point, &Col, nullptr))
			Point = Col;
		const vec2 NewAim = Point - From;
		if(length(NewAim) < 8.0f)
			return;
		const vec2 Scaled = normalize(NewAim) * std::max(length(Aim), 256.0f);
		In.m_TargetX = (int)std::round(Scaled.x);
		In.m_TargetY = (int)std::round(Scaled.y);
		if(!In.m_TargetX && !In.m_TargetY)
			In.m_TargetX = 1;
	};

	// Keep the recorded ray unless native lookahead proves re-aiming improves it.
	bool Tight = false;
	for(vec2 Offset : {vec2(-24, 0), vec2(24, 0), vec2(0, -24), vec2(0, 24)})
		Tight |= FreezePrediction::At(Pred, Id, Pos + Offset);
	const int Horizon = std::min(12, std::min((int)Track.m_vInputs.size(), (int)Track.m_vPath.size()) - Index);
	if(Track.m_CurOffset < (Tight ? .35f : 2.f) || Horizon < 3 || (!Prepared && !PrepareRealBase(Id)))
		return;

	// the other tee of the run plays its track in the simulation too
	const int Other = m_NumTracks == 2 ? 1 - Slot : -1;
	const int OtherId = Other >= 0 ? RealId(Other) : -1;
	const int aIds[MAX_TEES] = {Id, OtherId};
	const int Flags = pInput->m_PlayerFlags;
	auto Cost = [&](int Dir, int Ticks, bool Reanchor) {
		BotDetachedCopy(m_RealSim, m_RealBase, false);
		float Sum = 0.0f;
		for(int t = 0; t < Horizon; t++)
		{
			CCharacter *pSim = m_RealSim.GetCharacterById(Id);
			if(!pSim)
				return 1e9f;
			CNetObj_PlayerInput aIn[MAX_TEES];
			aIn[0] = ToWorld(Track.m_vInputs[Index + t], Track.m_aPlayBase);
			aIn[0].m_PlayerFlags = Flags;
			if(t < Ticks)
				aIn[0].m_Direction = Dir;
			if(Reanchor)
				Anchor(aIn[0], Index + t, pSim->Core()->m_Pos);
			if(OtherId >= 0)
				aIn[1] = ToWorld(TrackInput(m_aTracks[Other], Index + t), m_aTracks[Other].m_aPlayBase);
			const vec2 Before = pSim->Core()->m_Pos;
			StepReal(m_RealSim, aIds, aIn, OtherId >= 0 ? 2 : 1);
			pSim = m_RealSim.GetCharacterById(Id);
			if(!pSim)
				return 1e9f;
			if(FreezePrediction::Frozen(*pSim) || FreezePrediction::Touches(m_RealSim, Id, Before, pSim->Core()->m_Pos))
			{
				if(Index + t >= (int)Track.m_vFreezeContacts.size() || !Track.m_vFreezeContacts[Index + t])
					return 1e9f;
				Sum += 50.f; // retain manual recordings that deliberately use freeze
			}
			Sum += distance(pSim->Core()->m_Pos, Track.m_vPath[Index + t]) * (1.0f + t * 0.25f);
		}
		return Sum;
	};

	const int RecDir = pInput->m_Direction;
	const int64_t Start = BotNow();
	const int64_t Budget = BotFreq() * 3 / 1000;
	float BaseCost = Cost(RecDir, 0, false);
	bool HookUpcoming = false;
	for(int t = 0; t < Horizon; ++t)
		HookUpcoming |= Track.m_vInputs[Index + t].m_Hook && (Index + t == 0 || !TrackInput(Track, Index + t - 1).m_Hook);
	bool Reanchor = false;
	if(HookUpcoming)
	{
		const float AnchoredCost = Cost(RecDir, 0, true);
		if(AnchoredCost < BaseCost * .95f - .5f)
		{
			BaseCost = AnchoredCost;
			Reanchor = true;
			Anchor(*pInput, Index, Pos);
		}
	}
	float BestCost = BaseCost;
	int BestDir = RecDir;
	for(int Ticks : {1, 3, 6})
		for(int Dir = -1; Dir <= 1; Dir++)
		{
			if(Dir == RecDir || BotNow() - Start > Budget)
				continue;
			const float C = Cost(Dir, Ticks, Reanchor);
			if(C < BestCost)
			{
				BestCost = C;
				BestDir = Dir;
			}
		}
	if(BaseCost >= 1e8f && BestCost >= 1e8f && Track.m_CurOffset > 4.f)
	{
		StopPlayback("stopped: no freeze-free correction; braking to a safe stop");
		Track.m_EmergencyStop = true;
		SafeStopInput(Slot, pInput);
		return;
	}
	if(BestCost < 1e8f && BestDir != RecDir && BestCost < BaseCost * 0.85f - 1.0f)
	{
		pInput->m_Direction = BestDir;
		Track.m_NumCorrected++;
	}
}

bool CTas::SafeStopInput(int Slot, CNetObj_PlayerInput *pInput)
{
	if(Slot < 0 || Slot >= m_NumTracks || !m_aTracks[Slot].m_EmergencyStop)
		return false;
	auto &Track = m_aTracks[Slot];
	auto &World = GameClient()->m_RegularPredictedWorld;
	const int Id = RealId(Slot);
	auto *pChar = Id >= 0 ? World.GetCharacterById(Id) : nullptr;
	if(!pChar || FreezePrediction::Frozen(*pChar))
	{
		Track.m_EmergencyStop = false;
		return false;
	}
	const vec2 Pos = pChar->Core()->m_Pos;
	const vec2 Velocity = pChar->Core()->m_Vel;
	// Actual native freeze state is checked above; conservative swept margins
	// must not keep a stationary, unfrozen tee in the recovery loop forever.
	const bool Stable = pChar->IsGrounded() && length(Velocity) < .1f;
	Track.m_StopStableTicks = Stable ? Track.m_StopStableTicks + 1 : 0;
	if(Track.m_StopStableTicks >= 5)
	{
		Track.m_EmergencyStop = false;
		bool Stopping = false;
		for(int Other = 0; Other < m_NumTracks; ++Other)
			Stopping |= m_aTracks[Other].m_EmergencyStop;
		if(!Stopping)
			SetStatus("playback stopped: safe stop reached; return to the start spot");
		return false;
	}
	const int Flags = pInput->m_PlayerFlags;
	*pInput = NeutralFrom(SentInput(Track.m_Conn));
	pInput->m_PlayerFlags = Flags;
	pInput->m_Direction = Velocity.x > .5f ? -1 : Velocity.x < -.5f ? 1 :
									  0;
	FreezePrediction::Guard(World, Id, *pInput, Pos);
	return true;
}

CNetObj_PlayerInput CTas::PlaybackInput(int Slot, CNetObj_PlayerInput Base)
{
	// the input of one tee during STATE_PLAYING (Base = what would be sent without the TAS)
	STrack &Track = m_aTracks[Slot];
	const int Index = Client()->PredGameTick(g_Config.m_ClDummy) - m_PlayStartTick;
	const int Flags = Base.m_PlayerFlags;
	if(Index >= 0 && Track.m_CachedPlayIndex == Index)
	{
		auto In = Track.m_CachedPlayInput;
		In.m_PlayerFlags = Flags;
		return In;
	}
	CNetObj_PlayerInput In;
	if(Index >= 0 && Index < (int)Track.m_vInputs.size())
	{
		In = ToWorld(Track.m_vInputs[Index], Track.m_aPlayBase);
		In.m_PlayerFlags = Flags;
		CorrectInput(Slot, Index, &In);
	}
	else if(Index >= 0)
	{
		// this tee's track is over (or the whole run): let go of everything
		In = ToWorld(TrackInput(Track, Index), Track.m_aPlayBase);
		In.m_PlayerFlags = Flags;
	}
	else
	{
		In = NeutralFrom(SentInput(Track.m_Conn));
		In.m_PlayerFlags = Flags;
	}
	if(Index >= 0)
	{
		Track.m_CachedPlayIndex = Index;
		Track.m_CachedPlayInput = In;
	}
	return In;
}

// ---------------- per frame ----------------

bool CTas::IsAtRest(int Slot, int *pTick, vec2 *pPos)
{
	const int Id = RealId(Slot);
	if(Id < 0 || !GameClient()->m_Snap.m_aCharacters[Id].m_Active)
		return false;
	CCharacter *pChar = GameClient()->m_RegularPredictedWorld.GetCharacterById(Id);
	if(!pChar)
		return false;
	*pPos = pChar->Core()->m_Pos;
	*pTick = Client()->PredGameTick(g_Config.m_ClDummy);
	if(length(pChar->Core()->m_Vel) > 0.01f || !pChar->IsGrounded() || pChar->Core()->m_FreezeEnd != 0 || pChar->Core()->m_HookState > HOOK_IDLE)
		return false;
	return true;
}

void CTas::UpdateWait()
{
	const float Waited = Client()->LocalTime() - m_WaitStart;
	// waiting for the spawn: the tees of the new TAS (the run is not started yet, so there are no
	// tracks: check your tee and the dummy directly)
	if(m_State == STATE_WAIT_SPAWN)
	{
		const int WantTracks = m_HasPendingInputs ? m_PendingNumTracks : (g_Config.m_ClTasManagedDummies ? MAX_TEES : (WantDummy()?2:1));
		if(Waited > 6.0f)
		{
			// the kill didn't work (kill protection / team / the tee never stands still):
			// don't hang in the waiting state, start the TAS where the tee is
			if(!BeginWorld(WantTracks))
			{
				m_State = STATE_OFF;
				m_HasPendingInputs = false;
				SetStatus("timeout: no tee to control");
				return;
			}
			Activate(false);
			Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas", "the tee didn't stand still on the spawn (is kill allowed here?): started in place, stand on this spot and press 'Play on server' to play the run");
			return;
		}
		if(Waited < 1.0f) // the kill has to reach the server and the tee has to respawn
			return;
		// temporary tracks to use IsAtRest
		m_NumTracks = std::min(WantTracks,WantDummy()?2:1);
		m_aTracks[0].m_Conn = g_Config.m_ClDummy;
		m_aTracks[1].m_Conn = !g_Config.m_ClDummy;
		bool AllRest = true;
		for(int s = 0; s < m_NumTracks; s++)
		{
			STrack &Track = m_aTracks[s];
			int Tick;
			vec2 Pos;
			if(!IsAtRest(s, &Tick, &Pos))
			{
				Track.m_RestSinceTick = -1;
				AllRest = false;
				continue;
			}
			if(Track.m_RestSinceTick < 0 || distance(Pos, Track.m_RestPos) > 0.5f)
			{
				Track.m_RestSinceTick = Tick;
				Track.m_RestPos = Pos;
				AllRest = false;
				continue;
			}
			if(Tick - Track.m_RestSinceTick < 5)
				AllRest = false;
		}
		m_NumTracks = 0;
		if(!AllRest)
			return;
		if(!BeginWorld(WantTracks))
		{
			m_State = STATE_OFF;
			m_HasPendingInputs = false;
			SetStatus("no tee to control");
			return;
		}
		Activate(true);
		return;
	}

	// STATE_PLAY_WAIT: every tee of the run stands still on its start spot
	if(Waited < 1.0f)
		return;
	const float Tolerance = std::max((float)g_Config.m_ClTasStartTolerance, 0.01f);
	bool AllReady = true;
	bool Retry = false;
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		int Tick;
		vec2 Pos;
		const bool Rest = IsAtRest(s, &Tick, &Pos);
		Track.m_StartDist = RealId(s) >= 0 && GameClient()->m_RegularPredictedWorld.GetCharacterById(RealId(s)) ? distance(Pos, Track.m_StartPos) : -1.0f;
		Track.m_AtRest = false;
		if(!Rest)
		{
			Track.m_RestSinceTick = -1;
			AllReady = false;
			continue;
		}
		if(Track.m_RestSinceTick < 0 || distance(Pos, Track.m_RestPos) > 0.5f)
		{
			Track.m_RestSinceTick = Tick;
			Track.m_RestPos = Pos;
			AllReady = false;
			continue;
		}
		if(Tick - Track.m_RestSinceTick < 5)
		{
			AllReady = false;
			continue;
		}
		if(Track.m_StartDist > Tolerance)
		{
			AllReady = false;
			// map with several spawns: kill again, maybe we land on the right one
			if(m_FromSpawn && !m_UserMoved && Track.m_StartDist > 12.0f * 32.0f && m_KillRetries < 4)
				Retry = true;
			continue;
		}
		Track.m_AtRest = true;
	}
	if(Retry)
	{
		m_KillRetries++;
		KillTees();
		m_WaitStart = Client()->LocalTime();
		for(auto &Track : m_aTracks)
			Track.m_RestSinceTick = -1;
		char aBuf[128];
		str_format(aBuf, sizeof(aBuf), "playback: another spawn, kill again (%d/4)...", m_KillRetries);
		SetStatus(aBuf);
		return;
	}
	if(!AllReady)
	{
		// keep waiting: you walk there (the bot does the last pixels, see ReturnInput)
		const int Slot = ActiveSlot() >= 0 ? ActiveSlot() : 0;
		char aBuf[160];
		str_format(aBuf, sizeof(aBuf), "playback: go to the start spot%s (%.1f px away)", m_NumTracks == 2 ? "s" : "", m_aTracks[Slot].m_StartDist);
		str_copy(m_aStatus, aBuf);
		return;
	}

	m_PlayStartTick = Client()->PredGameTick(g_Config.m_ClDummy) + 1;
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		const CNetObj_PlayerInput Sent = SentInput(Track.m_Conn);
		Track.m_aPlayBase[0] = NormalizeReleased(Sent.m_Fire);
		Track.m_aPlayBase[1] = NormalizeReleased(Sent.m_NextWeapon);
		Track.m_aPlayBase[2] = NormalizeReleased(Sent.m_PrevWeapon);
		Track.m_Returning = false;
	}
	m_State = STATE_PLAYING;
	m_PlayDemo = g_Config.m_ClTasRecordDemo != 0;
	if(m_PlayDemo)
	{
		char aName[64];
		str_copy(aName, g_Config.m_ClTasName[0] ? g_Config.m_ClTasName : "run");
		str_sanitize_filename(aName);
		char aCmd[256];
		str_format(aCmd, sizeof(aCmd), "record \"tas_%s_%s\"", GameClient()->Map()->BaseName(), aName);
		Console()->ExecuteLine(aCmd, IConsole::CLIENT_ID_UNSPECIFIED);
	}
	SetStatus("playback running...");
}

void CTas::UpdatePlayback()
{
	const int Index = Client()->GameTick(g_Config.m_ClDummy) - m_PlayStartTick;
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		const int Id = RealId(s);
		if(Id < 0 || !GameClient()->m_Snap.m_aCharacters[Id].m_Active)
			continue;
		const CNetObj_Character &Cur = GameClient()->m_Snap.m_aCharacters[Id].m_Cur;
		if(Index >= 0 && Index < (int)Track.m_vPath.size())
		{
			Track.m_CurDesync = distance(vec2(Cur.m_X, Cur.m_Y), Track.m_vPath[Index]);
			Track.m_MaxDesync = std::max(Track.m_MaxDesync, Track.m_CurDesync);
		}
	}
	if(m_NumTracks == 2 && !Client()->DummyConnected())
	{
		StopPlayback("stopped: the dummy disconnected");
		return;
	}
	if(Index >= RunLength() + 5)
		StopPlayback("finished");
}

void CTas::UpdateTime()
{
	const int64_t Now = time_get();
	double Dt = m_LastTime ? (Now - m_LastTime) / (double)time_freq() : 0.0;
	m_LastTime = Now;
	Dt = std::clamp(Dt, 0.0, 0.1);
	PollUserInput();
	if(m_HoldRewind)
	{
		m_TimeAcc += Dt * SERVER_TICK_SPEED * g_Config.m_ClTasRewindSpeed / 100.0;
		const int n = (int)m_TimeAcc;
		m_TimeAcc -= n;
		if(n > 0)
			Goto(m_Tick - n);
		m_Paused = true;
		m_Intra = 1.0f;
		return;
	}

	const bool Run = !m_Paused || m_HoldForward;
	if(!Run || (AnyUiActive() && m_RecordMode))
	{
		m_TimeAcc = 0.0;
		m_Intra = 1.0f;
		return;
	}

	const int Speed = m_HoldForward && m_Paused ? g_Config.m_ClTasRewindSpeed : g_Config.m_ClTasSpeed;
	m_TimeAcc += Dt * SERVER_TICK_SPEED * Speed / 100.0;
	int Steps = 0;
	// never spend more than ~12 ms per frame on the simulation, otherwise the client freezes
	// (the more it lags, the more ticks it has to catch up -> it never recovers)
	const int64_t Budget = time_freq() * 12 / 1000;
	while(m_TimeAcc >= 1.0 && Steps < 50)
	{
		if(Steps > 0 && time_get() - Now > Budget)
		{
			m_TimeAcc = 0.0;
			break;
		}
		m_TimeAcc -= 1.0;
		Steps++;
		const bool WasPaused = m_Paused;
		if(!Advance(m_RecordMode))
		{
			m_Paused = true;
			m_TimeAcc = 0.0;
			if(TasChar())
				SetStatus(m_RecordMode ? "end of the run: this tee is not part of the TAS (switch back with cl_dummy)" : "end of the recording: switch to record mode (tas_mode) to continue");
			break;
		}
		if(m_Paused && !WasPaused)
		{
			m_TimeAcc = 0.0; // auto pause
			break;
		}
	}
	if(Steps >= 50)
		m_TimeAcc = 0.0;
	m_Intra = std::clamp((float)m_TimeAcc, 0.0f, 1.0f);
	if(m_Paused && !m_HoldForward)
		m_Intra = 1.0f;
}

void CTas::UpdatePreview()
{
	if(!g_Config.m_ClTasPreview || !TasChar())
	{
		for(auto &vPreview : m_avPreview)
			vPreview.clear();
		m_PreviewVersion = -1;
		return;
	}

	const int Slot = ActiveSlot();
	CNetObj_PlayerInput Held;
	mem_zero(&Held, sizeof(Held));
	if(Slot >= 0)
	{
		const CNetObj_PlayerInput Prev = m_Tick > 0 ? TrackInput(m_aTracks[Slot], m_Tick - 1) : TrackInput(STrack(), 0);
		Held = SampleUserInput(Prev, false);
	}

	// only recomputed when something changed (a copy of the world + N ticks every frame made the client hang)
	const bool SameState = m_PreviewVersion == m_WorldVersion && m_PreviewTick == m_Tick &&
			       m_PreviewLen == g_Config.m_ClTasPreviewTicks && m_PreviewRecord == m_RecordMode && m_PreviewSlot == Slot;
	if(SameState)
	{
		CNetObj_PlayerInput A = Held, B = m_PreviewHeld;
		const bool SameKeys = mem_comp(&A, &B, sizeof(A)) == 0;
		A.m_TargetX = B.m_TargetX = 0;
		A.m_TargetY = B.m_TargetY = 0;
		const bool OnlyAim = !SameKeys && mem_comp(&A, &B, sizeof(A)) == 0;
		if(SameKeys)
			return;
		// only the mouse moved: at most ~30 times per second
		if(OnlyAim && time_get() - m_PreviewTime < time_freq() / 30)
			return;
	}
	m_PreviewVersion = m_WorldVersion;
	m_PreviewTick = m_Tick;
	m_PreviewLen = g_Config.m_ClTasPreviewTicks;
	m_PreviewRecord = m_RecordMode;
	m_PreviewSlot = Slot;
	m_PreviewHeld = Held;
	m_PreviewTime = time_get();

	for(auto &vPreview : m_avPreview)
		vPreview.clear();
	BotDetachedCopy(m_PreviewWorld, m_World, false);
	// remove the pickups it can't reach (cheaper)
	{
		const vec2 Center = m_aTracks[ViewSlot()].m_CurCore.m_Pos;
		const float Reach = 60.0f * g_Config.m_ClTasPreviewTicks + 200.0f;
		CEntity *pNext = nullptr;
		for(CEntity *pEnt = m_PreviewWorld.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pNext)
		{
			pNext = pEnt->TypeNext();
			if(distance(pEnt->GetPos(), Center) > Reach)
				pEnt->Destroy();
		}
	}
	const bool UseHeld = Slot >= 0 && m_RecordMode;
	for(int t = 0; t < g_Config.m_ClTasPreviewTicks; t++)
	{
		const int Index = m_Tick + t;
		// record mode: the tee you control does what you hold now, the other one plays its track
		StepWorld(m_PreviewWorld, Index, UseHeld ? Slot : -1, UseHeld ? &Held : nullptr);
		bool Any = false;
		for(int s = 0; s < m_NumTracks; s++)
		{
			CCharacter *pChar = m_PreviewWorld.GetCharacterById(m_aTracks[s].m_Id);
			if(!pChar)
				continue;
			m_avPreview[s].push_back(pChar->Core()->m_Pos);
			Any = true;
		}
		if(!Any)
			break;
	}
}

bool CTas::OverrideInput(CNetObj_PlayerInput *pInput)
{
	// the tee you control (connection g_Config.m_ClDummy)
	const int Conn = g_Config.m_ClDummy;
	bool Changed = false;
	switch(m_State)
	{
	case STATE_OFF:
		break;
	case STATE_WAIT_SPAWN:
		*pInput = NeutralFrom(*pInput);
		Changed = true;
		break;
	case STATE_ACTIVE:
	{
		// the real tee stands still while the TAS runs (a tee that is not part of the TAS is yours)
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			break;
		*pInput = NeutralFrom(*pInput);
		SafeStopInput(Slot, pInput);
		Changed = true;
		break;
	}
	case STATE_PLAY_WAIT:
	{
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			break;
		// the tee is yours: walk to the start spot. As soon as you press something, the bot lets go
		if(!AnyUiActive() && (pInput->m_Direction || pInput->m_Jump || pInput->m_Hook))
		{
			m_UserMoved = true;
			m_aTracks[Slot].m_Returning = false;
			break;
		}
		// you stand still: the bot walks / jumps the last bit exactly onto the spot (cl_tas_auto_return)
		if(ReturnInput(Slot, pInput))
			Changed = true;
		break;
	}
	case STATE_PLAYING:
	{
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			break;
		*pInput = PlaybackInput(Slot, *pInput);
		Changed = true;
		break;
	}
	}
	return Changed;
}

bool CTas::OverrideDummyInput(CNetObj_PlayerInput *pInput)
{
	// the other connection (your dummy, or your main tee while you play the dummy)
	if(m_State == STATE_OFF || !Client()->DummyConnected())
		return false;
	const int Conn = !g_Config.m_ClDummy;
	CNetObj_PlayerInput Base = GameClient()->m_DummyInput;
	const CNetObj_PlayerInput Sent = SentInput(Conn);
	Base.m_Fire = Sent.m_Fire;
	Base.m_NextWeapon = Sent.m_NextWeapon;
	Base.m_PrevWeapon = Sent.m_PrevWeapon;
	Base.m_PlayerFlags = PLAYERFLAG_PLAYING;
	switch(m_State)
	{
	case STATE_OFF:
		return false;
	case STATE_WAIT_SPAWN:
	{
		const bool Dummy = (m_HasPendingInputs ? m_PendingNumTracks >= 2 : true) && WantDummy();
		if(!Dummy)
			return false;
		*pInput = NeutralFrom(Base);
		return true;
	}
	case STATE_ACTIVE:
	{
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			return false;
		*pInput = NeutralFrom(Base);
		SafeStopInput(Slot, pInput);
		return true;
	}
	case STATE_PLAY_WAIT:
	{
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			return false;
		// nobody controls this tee now: stand still, the bot does the last pixels to the start spot
		CNetObj_PlayerInput In = NeutralFrom(Base);
		ReturnInput(Slot, &In);
		*pInput = In;
		return true;
	}
	case STATE_PLAYING:
	{
		const int Slot = SlotOfConn(Conn);
		if(Slot < 0)
			return false;
		*pInput = PlaybackInput(Slot, Base);
		return true;
	}
	}
	return false;
}

void CTas::OverrideRender()
{
	if(m_State != STATE_ACTIVE || m_ShowRealTee)
		return;
	const int View = ActiveSlot();
	for(int s = 0; s < m_NumTracks; s++)
	{
		STrack &Track = m_aTracks[s];
		if(!Track.m_HasCore || Track.m_Id < 0 || !GameClient()->m_Snap.m_aCharacters[Track.m_Id].m_Active)
			continue;
		auto &ClientData = GameClient()->m_aClients[Track.m_Id];
		ClientData.m_Predicted = Track.m_CurCore;
		ClientData.m_PrevPredicted = Track.m_PrevCore;
		Track.m_PrevCore.Write(&ClientData.m_RenderPrev);
		Track.m_CurCore.Write(&ClientData.m_RenderCur);
		ClientData.m_RenderPrev.m_Weapon = Track.m_CurWeapon;
		ClientData.m_RenderCur.m_Weapon = Track.m_CurWeapon;
		ClientData.m_IsPredicted = true;
		ClientData.m_IsPredictedLocal = true;
		const vec2 Pos = mix(Track.m_PrevCore.m_Pos, Track.m_CurCore.m_Pos, m_Intra);
		ClientData.m_RenderPos = Pos;
		// the camera follows the TAS tee you control
		if(s == View || (View < 0 && s == 0 && Track.m_Id == GameClient()->m_Snap.m_LocalClientId))
			GameClient()->m_LocalCharacterPos = Pos;
	}
}

void CTas::RenderWorldDebug()
{
	const CCamera &Camera = GameClient()->m_Camera;
	Graphics()->MapScreenToInterface(Camera.m_Center.x, Camera.m_Center.y, Camera.m_Zoom);
	Graphics()->TextureClear();

	std::vector<IGraphics::CLineItem> vLines;
	auto DrawPath = [&](const std::vector<vec2> &vPath, int From, int To, ColorRGBA Color) {
		From = std::max(From, 1);
		To = std::min(To, (int)vPath.size());
		if(To - From < 1)
			return;
		const int Stride = std::max(1, (To - From) / 6000);
		vLines.clear();
		for(int i = From; i < To; i += Stride)
			vLines.emplace_back(vPath[std::max(0, i - Stride)], vPath[i]);
		Graphics()->LinesBegin();
		Graphics()->SetColor(Color);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	};

	const int Active = ActiveSlot();
	for(int s = 0; s < m_NumTracks; s++)
	{
		const STrack &Track = m_aTracks[s];
		const bool Mine = s == Active || m_NumTracks == 1;
		// your tee: green / grey, the other tee: violet / dark violet
		const ColorRGBA Done = Mine ? ColorRGBA(0.3f, 1.0f, 0.4f, 0.8f) : ColorRGBA(0.8f, 0.45f, 1.0f, 0.7f);
		const ColorRGBA Future = Mine ? ColorRGBA(0.7f, 0.7f, 0.7f, 0.6f) : ColorRGBA(0.55f, 0.4f, 0.7f, 0.5f);
		if(g_Config.m_ClTasShowPath)
		{
			DrawPath(Track.m_vPath, 1, m_State == STATE_ACTIVE ? m_Tick : (int)Track.m_vPath.size(), Done);
			if(m_State == STATE_ACTIVE)
				DrawPath(Track.m_vPath, m_Tick + 1, (int)Track.m_vPath.size(), Future);
		}
		// playback: line from the tee to its start spot
		if(m_State == STATE_PLAY_WAIT)
		{
			const int Id = RealId(s);
			if(Id >= 0 && GameClient()->m_Snap.m_aCharacters[Id].m_Active)
			{
				const vec2 TeePos = GameClient()->m_aClients[Id].m_RenderPos;
				IGraphics::CLineItem Line(TeePos, Track.m_StartPos);
				Graphics()->LinesBegin();
				Graphics()->SetColor(1.0f, 0.85f, 0.3f, 0.7f);
				Graphics()->LinesDraw(&Line, 1);
				Graphics()->LinesEnd();
			}
			Graphics()->QuadsBegin();
			Graphics()->SetColor(Track.m_AtRest ? ColorRGBA(0.4f, 1.0f, 0.5f, 0.3f) : ColorRGBA(1.0f, 0.85f, 0.3f, 0.25f));
			Graphics()->DrawCircle(Track.m_StartPos.x, Track.m_StartPos.y, 16.0f, 24);
			Graphics()->QuadsEnd();
		}
		// the start spot of the run (the playback starts there)
		if(m_State == STATE_ACTIVE || m_State == STATE_PLAY_WAIT)
		{
			Graphics()->QuadsBegin();
			Graphics()->SetColor(1.0f, 0.85f, 0.3f, m_State == STATE_PLAY_WAIT ? 0.8f : 0.35f);
			Graphics()->DrawCircle(Track.m_StartPos.x, Track.m_StartPos.y, 5.0f, 16);
			Graphics()->QuadsEnd();
		}
		if(m_State == STATE_ACTIVE && g_Config.m_ClTasPreview && m_avPreview[s].size() >= 2)
		{
			std::vector<vec2> vPreview;
			vPreview.push_back(Track.m_CurCore.m_Pos);
			vPreview.insert(vPreview.end(), m_avPreview[s].begin(), m_avPreview[s].end());
			DrawPath(vPreview, 1, (int)vPreview.size(), Mine ? ColorRGBA(0.3f, 0.7f, 1.0f, 0.9f) : ColorRGBA(0.75f, 0.5f, 1.0f, 0.6f));
		}
	}

	if(m_State == STATE_ACTIVE && g_Config.m_ClTasShowProjectiles)
	{
		Graphics()->QuadsBegin();
		Graphics()->SetColor(1.0f, 0.8f, 0.2f, 0.9f);
		for(CEntity *pEnt = m_World.FindFirst(CGameWorld::ENTTYPE_PROJECTILE); pEnt; pEnt = pEnt->TypeNext())
		{
			CProjectile *pProj = (CProjectile *)pEnt;
			const float Time = (m_World.GameTick() - pProj->GetStartTick()) / (float)SERVER_TICK_SPEED;
			const vec2 Pos = pProj->GetPos(Time);
			Graphics()->DrawCircle(Pos.x, Pos.y, 6.0f, 12);
		}
		Graphics()->QuadsEnd();

		vLines.clear();
		for(CEntity *pEnt = m_World.FindFirst(CGameWorld::ENTTYPE_LASER); pEnt; pEnt = pEnt->TypeNext())
		{
			CLaser *pLaser = dynamic_cast<CLaser *>(pEnt);
			if(pLaser)
				vLines.emplace_back(pLaser->GetFrom(), pLaser->GetPos());
		}
		if(!vLines.empty())
		{
			Graphics()->LinesBegin();
			Graphics()->SetColor(1.0f, 0.3f, 0.3f, 0.9f);
			Graphics()->LinesDraw(vLines.data(), vLines.size());
			Graphics()->LinesEnd();
		}
	}
}

void CTas::RenderHud()
{
	if(!g_Config.m_ClTasHud && m_State != STATE_PLAY_WAIT)
		return;
	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);

	char aaLines[8][256];
	int NumLines = 0;
	const int MaxLines = 8;
	const char *pMode = m_RecordMode ? "REC" : "REPLAY";
	const int Active = ActiveSlot();
	if(m_State == STATE_ACTIVE)
	{
		str_format(aaLines[NumLines++], sizeof(aaLines[0]), "TAS %s  %s  speed %d%%  tick %d / %d  (%.2f s)", pMode,
			m_HoldRewind ? "<< REWIND" : (m_HoldForward ? ">> FORWARD" : (m_Paused ? "PAUSED" : "RUNNING")),
			g_Config.m_ClTasSpeed, m_Tick, RunLength(), m_Tick / (float)SERVER_TICK_SPEED);
		if(m_NumTracks == 2)
		{
			const int TrackMain = SlotOfConn(0), TrackDummy = SlotOfConn(1);
			str_format(aaLines[NumLines++], sizeof(aaLines[0]), "recording: %s   (main %d ticks, dummy %d ticks%s)   cl_dummy = switch the tee",
				Active < 0 ? "-" : (m_aTracks[Active].m_Conn ? "DUMMY" : "MAIN TEE"),
				TrackMain >= 0 ? (int)m_aTracks[TrackMain].m_vInputs.size() : 0, TrackDummy >= 0 ? (int)m_aTracks[TrackDummy].m_vInputs.size() : 0,
				g_Config.m_ClDummyCopyMoves ? ", copy moves ON" : "");
		}
		else if(m_NumTracks > 2)
			str_format(aaLines[NumLines++],sizeof(aaLines[0]),"Local tracks: %d   recording %d   tas_track N switches the tee",m_NumTracks,Active+1);
		else if(Active < 0)
			str_copy(aaLines[NumLines++], "this tee is not part of the TAS - switch back with cl_dummy", sizeof(aaLines[0]));
		const int View = ViewSlot();
		if(View >= 0 && m_aTracks[View].m_HasCore)
		{
			const CCharacterCore &Core = m_aTracks[View].m_CurCore;
			str_format(aaLines[NumLines++], sizeof(aaLines[0]), "pos %.2f %.2f   vel %.2f %.2f   (%.1f bps)", Core.m_Pos.x, Core.m_Pos.y,
				Core.m_Vel.x, Core.m_Vel.y, length(Core.m_Vel) * SERVER_TICK_SPEED / 32.0f);
		}
		if(View >= 0 && m_Tick > 0 && m_Tick - 1 < (int)m_aTracks[View].m_vInputs.size())
		{
			const CNetObj_PlayerInput &In = m_aTracks[View].m_vInputs[m_Tick - 1];
			str_format(aaLines[NumLines++], sizeof(aaLines[0]), "last input: %s %s %s %s  aim %d %d  weapon %d", In.m_Direction < 0 ? "LEFT " : (In.m_Direction > 0 ? "RIGHT" : "  -  "),
				In.m_Jump ? "JUMP" : " -  ", In.m_Hook ? "HOOK" : " -  ", (In.m_Fire & 1) ? "FIRE" : " -  ", In.m_TargetX, In.m_TargetY, In.m_WantedWeapon);
		}
		for(int s = 0; s < m_NumTracks; s++)
		{
			if(TasFrozen(SlotChar(s)) && NumLines < MaxLines)
				str_format(aaLines[NumLines++], sizeof(aaLines[0]), "%s FROZEN", m_NumTracks == 2 ? (m_aTracks[s].m_Conn ? "DUMMY" : "MAIN TEE") : "TEE");
		}
		if(g_Config.m_ClTasHudHelp && NumLines < MaxLines)
		{
			// the keys of the most important commands (tas_bind_defaults binds them), looked up once a second
			static char s_aHelp[256] = "";
			static int64_t s_HelpTime = 0;
			if(!s_HelpTime || time_get() - s_HelpTime > time_freq())
			{
				s_HelpTime = time_get();
				CBinds &Binds = GameClient()->m_Binds;
				struct SKey
				{
					const char *m_pCmd;
					const char *m_pName;
				};
				static const SKey s_aKeys[] = {{"tas_pause", "pause"}, {"tas_step", "step"}, {"tas_back", "back"}, {"+tas_rewind", "rewind"}, {"+tas_forward", "forward"}, {"tas_mode", "rec/replay"}, {"tas_undo", "undo"}, {"tas_speed_down", "slower"}, {"tas_speed_up", "faster"}, {"tas_play", "play"}, {"toggle cl_dummy 0 1", "switch tee"}, {"tas_toggle", "stop"}};
				s_aHelp[0] = '\0';
				int NumBound = 0;
				for(const SKey &Key : s_aKeys)
				{
					if(str_comp(Key.m_pCmd, "toggle cl_dummy 0 1") == 0 && m_NumTracks < 2)
						continue;
					char aKey[64];
					Binds.GetKey(Key.m_pCmd, aKey, sizeof(aKey));
					if(!aKey[0])
						continue;
					char aPart[96];
					str_format(aPart, sizeof(aPart), "%s[%s] %s", NumBound ? "  " : "", aKey, Key.m_pName);
					str_append(s_aHelp, aPart);
					NumBound++;
				}
				if(NumBound == 0)
					str_copy(s_aHelp, "no TAS keys bound: type tas_bind_defaults in the console (F1) or use the button in the TAS settings");
			}
			const char *aHelp = s_aHelp;
			str_copy(aaLines[NumLines++], aHelp, sizeof(aaLines[0]));
		}
	}
	else if(m_State == STATE_PLAYING)
	{
		const int Index = Client()->GameTick(g_Config.m_ClDummy) - m_PlayStartTick;
		float Cur = 0.0f, Max = 0.0f, Offset = 0.0f;
		for(int s = 0; s < m_NumTracks; s++)
		{
			Cur = std::max(Cur, m_aTracks[s].m_CurDesync);
			Max = std::max(Max, m_aTracks[s].m_MaxDesync);
			Offset = std::max(Offset, m_aTracks[s].m_CurOffset);
		}
		str_format(aaLines[NumLines++], sizeof(aaLines[0]), "TAS PLAYBACK ON SERVER%s  tick %d / %d   desync %.1f px (max %.1f)%s", m_NumTracks == 2 ? " (2 tees)" : "", std::max(Index, 0), RunLength(), Cur, Max, m_PlayDemo ? "   [demo]" : "");
		if(g_Config.m_ClTasCorrect)
			str_format(aaLines[NumLines++], sizeof(aaLines[0]), "correction: offset %.1f px, %d ticks corrected", Offset, NumCorrected());
	}
	else if(m_State == STATE_WAIT_SPAWN)
	{
		str_copy(aaLines[NumLines++], "TAS: waiting until the tee stands still on the spawn...", sizeof(aaLines[0]));
	}
	else if(m_State == STATE_PLAY_WAIT)
	{
		bool Returning = false;
		for(int s = 0; s < m_NumTracks; s++)
			Returning = Returning || m_aTracks[s].m_Returning;
		str_copy(aaLines[NumLines++], Returning ? "TAS: going back to the start spot..." : "TAS: waiting until the tee stands still on the start spot...", sizeof(aaLines[0]));
	}
	if(m_aStatus[0] && NumLines < MaxLines)
		str_copy(aaLines[NumLines++], m_aStatus, sizeof(aaLines[0]));

	const float FontSize = 6.0f;
	const float x = 5.0f;
	float y = 70.0f;
	float MaxWidth = 0.0f;
	for(int i = 0; i < NumLines; i++)
		MaxWidth = std::max(MaxWidth, TextRender()->TextWidth(FontSize, aaLines[i], -1, -1.0f));
	Graphics()->DrawRect(x - 3.0f, y - 2.0f, MaxWidth + 6.0f, NumLines * (FontSize + 2.0f) + 3.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.4f), IGraphics::CORNER_ALL, 3.0f);
	for(int i = 0; i < NumLines; i++)
	{
		TextRender()->TextColor(i == 0 ? ColorRGBA(1.0f, 0.85f, 0.3f, 1.0f) : TextRender()->DefaultTextColor());
		TextRender()->Text(x, y, FontSize, aaLines[i], -1.0f);
		y += FontSize + 2.0f;
	}
	TextRender()->TextColor(TextRender()->DefaultTextColor());

	// playback: big message in the middle of the screen
	if(m_State == STATE_PLAY_WAIT)
	{
		const float Tolerance = std::max((float)g_Config.m_ClTasStartTolerance, 0.01f);
		// the tee that is not ready yet (the one you control first)
		int Slot = ActiveSlot() >= 0 ? ActiveSlot() : 0;
		for(int s = 0; s < m_NumTracks; s++)
		{
			const int Id = RealId(s);
			CCharacter *pChar = Id >= 0 ? GameClient()->m_RegularPredictedWorld.GetCharacterById(Id) : nullptr;
			const float d = pChar ? distance(pChar->Core()->m_Pos, m_aTracks[s].m_StartPos) : -1.0f;
			if(s == Slot && d >= 0.0f && d <= Tolerance && m_NumTracks == 2)
				Slot = 1 - s; // this one is fine: show the other one
		}
		const int Id = RealId(Slot);
		float Dist = -1.0f;
		if(Id >= 0)
			if(CCharacter *pChar = GameClient()->m_RegularPredictedWorld.GetCharacterById(Id))
				Dist = distance(pChar->Core()->m_Pos, m_aTracks[Slot].m_StartPos);
		const bool OnSpot = Dist >= 0.0f && Dist <= Tolerance;
		const bool Yours = m_aTracks[Slot].m_Conn == g_Config.m_ClDummy;
		const char *pTitle = OnSpot ? "Стойте на месте - запуск..." : (Yours ? "Пройдите в начальную точку" : "Поставьте дамми в его начальную точку");
		char aSub[192];
		if(Dist < 0.0f)
			str_copy(aSub, "ждём тишку...");
		else if(OnSpot)
			str_copy(aSub, "не нажимайте ничего, запись стартует сама");
		else if(m_aTracks[Slot].m_Returning)
			str_format(aSub, sizeof(aSub), "до точки %.1f px - бот доводит точно, не нажимайте ничего", Dist);
		else if(!Yours)
			str_format(aSub, sizeof(aSub), "дамми: до точки %.0f px - переключитесь на него (cl_dummy) и доведите", Dist);
		else if(g_Config.m_ClTasAutoReturn >= 1 && Dist <= 96.0f)
			str_format(aSub, sizeof(aSub), "до точки %.1f px - остановитесь, бот доведёт до пикселя", Dist);
		else
			str_format(aSub, sizeof(aSub), "до точки %.0f px (жёлтый круг) - встаньте туда и не двигайтесь", Dist);
		const char *pHint = "tas_play_stop - отмена";
		const float TitleSize = 16.0f, SubSize = 8.0f;
		const float TitleW = TextRender()->TextWidth(TitleSize, pTitle, -1, -1.0f);
		const float SubW = TextRender()->TextWidth(SubSize, aSub, -1, -1.0f);
		const float HintW = TextRender()->TextWidth(6.0f, pHint, -1, -1.0f);
		const float BoxW = std::max(TitleW, std::max(SubW, HintW)) + 16.0f;
		const float BoxY = Height * 0.22f;
		Graphics()->DrawRect(Width / 2.0f - BoxW / 2.0f, BoxY - 4.0f, BoxW, TitleSize + SubSize + 6.0f + 18.0f, ColorRGBA(0.0f, 0.0f, 0.0f, 0.5f), IGraphics::CORNER_ALL, 5.0f);
		TextRender()->TextColor(OnSpot ? ColorRGBA(0.4f, 1.0f, 0.5f, 1.0f) : ColorRGBA(1.0f, 0.85f, 0.3f, 1.0f));
		TextRender()->Text(Width / 2.0f - TitleW / 2.0f, BoxY, TitleSize, pTitle, -1.0f);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
		TextRender()->Text(Width / 2.0f - SubW / 2.0f, BoxY + TitleSize + 4.0f, SubSize, aSub, -1.0f);
		TextRender()->TextColor(0.7f, 0.7f, 0.7f, 1.0f);
		TextRender()->Text(Width / 2.0f - HintW / 2.0f, BoxY + TitleSize + SubSize + 8.0f, 6.0f, pHint, -1.0f);
		TextRender()->TextColor(TextRender()->DefaultTextColor());
	}
}

void CTas::OnRender()
{
	if(m_State == STATE_OFF || Client()->State() != IClient::STATE_ONLINE)
		return;

	if(m_State == STATE_WAIT_SPAWN || m_State == STATE_PLAY_WAIT)
		UpdateWait();
	else if(m_State == STATE_PLAYING)
		UpdatePlayback();
	else if(m_State == STATE_ACTIVE)
	{
		UpdateDummySwitch();
		UpdateTime();
		if(m_State == STATE_ACTIVE)
			UpdatePreview();
	}

	if(m_State == STATE_ACTIVE || m_State == STATE_PLAYING || m_State == STATE_PLAY_WAIT)
		RenderWorldDebug();
	RenderHud();
}

// ---------------- speed / keys ----------------

static const int s_aTasSpeeds[] = {1, 2, 5, 10, 25, 50, 75, 100, 150, 200, 300, 400};

void CTas::SpeedUp()
{
	for(int Speed : s_aTasSpeeds)
	{
		if(Speed > g_Config.m_ClTasSpeed)
		{
			g_Config.m_ClTasSpeed = Speed;
			break;
		}
	}
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "TAS speed %d%%", g_Config.m_ClTasSpeed);
	SetStatus(aBuf);
}

void CTas::SpeedDown()
{
	for(int i = (int)std::size(s_aTasSpeeds) - 1; i >= 0; i--)
	{
		if(s_aTasSpeeds[i] < g_Config.m_ClTasSpeed)
		{
			g_Config.m_ClTasSpeed = s_aTasSpeeds[i];
			break;
		}
	}
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "TAS speed %d%%", g_Config.m_ClTasSpeed);
	SetStatus(aBuf);
}

int CTas::BindDefaults()
{
	// only keys that are still free (your own binds are never overwritten)
	struct SBind
	{
		int m_Key;
		int m_Mod;
		const char *m_pCmd;
	};
	const int Ctrl = 1 << KeyModifier::CTRL;
	const SBind aBinds[] = {
		{KEY_F5, 0, "tas_toggle"},
		{KEY_F6, 0, "tas_pause"},
		{KEY_F7, 0, "tas_back"},
		{KEY_F8, 0, "tas_step"},
		{KEY_R, 0, "+tas_rewind"},
		{KEY_F, 0, "+tas_forward"},
		{KEY_G, 0, "tas_mode"},
		{KEY_PAGEUP, 0, "tas_speed_up"},
		{KEY_PAGEDOWN, 0, "tas_speed_down"},
		{KEY_Z, Ctrl, "tas_undo"},
		{KEY_Y, Ctrl, "tas_redo"},
		{KEY_S, Ctrl, "tas_save"},
		{KEY_L, Ctrl, "tas_load"},
		{KEY_P, Ctrl, "tas_play"},
		{KEY_HOME, 0, "tas_savestate 1"},
		{KEY_END, 0, "tas_loadstate 1"},
		{KEY_X, 0, "toggle cl_dummy 0 1"},
	};
	CBinds &Binds = GameClient()->m_Binds;
	int Num = 0;
	char aSkipped[512] = "";
	for(const SBind &Bind : aBinds)
	{
		const char *pOld = Binds.Get(Bind.m_Key, Bind.m_Mod);
		char aName[64];
		Binds.GetKeyBindName(Bind.m_Key, Bind.m_Mod, aName, sizeof(aName));
		if(pOld[0])
		{
			if(str_comp(pOld, Bind.m_pCmd) != 0)
			{
				char aPart[96];
				str_format(aPart, sizeof(aPart), "%s%s (%s)", aSkipped[0] ? ", " : "", aName, Bind.m_pCmd);
				str_append(aSkipped, aPart);
			}
			continue;
		}
		Binds.Bind(Bind.m_Key, Bind.m_pCmd, false, Bind.m_Mod);
		Num++;
	}
	char aBuf[768];
	if(aSkipped[0])
		str_format(aBuf, sizeof(aBuf), "TAS keys: %d bound. Already used by you (not changed): %s", Num, aSkipped);
	else
		str_format(aBuf, sizeof(aBuf), "TAS keys: %d bound (F5 start/stop, F6 pause, F7/F8 back/step, R/F hold rewind/forward, G rec/replay, PgUp/PgDn speed, Ctrl+Z/Y undo/redo, Ctrl+S/L save/load, Ctrl+P play, Home/End savestate, X switch tee)", Num);
	SetStatus(aBuf);
	return Num;
}

// ---------------- console ----------------

void CTas::ConToggle(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Toggle(); }
void CTas::ConStart(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Start(); }
void CTas::ConStop(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Stop(); }

void CTas::ConPause(IConsole::IResult *pResult, void *pUserData)
{
	CTas *pSelf = (CTas *)pUserData;
	if(pResult->NumArguments())
		pSelf->SetPaused(pResult->GetInteger(0) != 0);
	else
		pSelf->TogglePause();
}

void CTas::ConStep(IConsole::IResult *pResult, void *pUserData)
{
	((CTas *)pUserData)->Step(pResult->NumArguments() ? std::max(1, pResult->GetInteger(0)) : g_Config.m_ClTasStepTicks);
}

void CTas::ConBack(IConsole::IResult *pResult, void *pUserData)
{
	((CTas *)pUserData)->Back(pResult->NumArguments() ? std::max(1, pResult->GetInteger(0)) : g_Config.m_ClTasStepTicks);
}

void CTas::ConGoto(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Goto(pResult->GetInteger(0)); }
void CTas::ConRestart(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Restart(); }

void CTas::ConMode(IConsole::IResult *pResult, void *pUserData)
{
	CTas *pSelf = (CTas *)pUserData;
	if(pResult->NumArguments())
		pSelf->SetRecordMode(pResult->GetInteger(0) != 0);
	else
		pSelf->ToggleMode();
}

void CTas::ConClear(IConsole::IResult *pResult, void *pUserData)
{
	const bool All = pResult->NumArguments() && str_comp_nocase(pResult->GetString(0), "all") == 0;
	((CTas *)pUserData)->ClearFromHere(All);
}

void CTas::ConSpeed(IConsole::IResult *pResult, void *pUserData)
{
	CTas *pSelf = (CTas *)pUserData;
	if(pResult->NumArguments())
		g_Config.m_ClTasSpeed = std::clamp(pResult->GetInteger(0), 1, 400);
	char aBuf[64];
	str_format(aBuf, sizeof(aBuf), "TAS speed %d%%", g_Config.m_ClTasSpeed);
	pSelf->SetStatus(aBuf);
}

void CTas::ConSpeedUp(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->SpeedUp(); }
void CTas::ConSpeedDown(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->SpeedDown(); }

void CTas::ConForward(IConsole::IResult *pResult, void *pUserData)
{
	CTas *pSelf = (CTas *)pUserData;
	pSelf->m_HoldForward = pResult->GetInteger(0) != 0;
	pSelf->m_TimeAcc = 0.0;
	pSelf->m_LastTime = time_get();
}

void CTas::ConRewind(IConsole::IResult *pResult, void *pUserData)
{
	CTas *pSelf = (CTas *)pUserData;
	pSelf->m_HoldRewind = pResult->GetInteger(0) != 0;
	pSelf->m_TimeAcc = 0.0;
	pSelf->m_LastTime = time_get();
}

void CTas::ConSaveState(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->SaveState(pResult->GetInteger(0) - 1); }
void CTas::ConLoadState(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->LoadState(pResult->GetInteger(0) - 1); }

void CTas::ConSave(IConsole::IResult *pResult, void *pUserData)
{
	((CTas *)pUserData)->SaveFile(pResult->NumArguments() ? pResult->GetString(0) : g_Config.m_ClTasName);
}

void CTas::ConLoad(IConsole::IResult *pResult, void *pUserData)
{
	((CTas *)pUserData)->LoadFile(pResult->NumArguments() ? pResult->GetString(0) : g_Config.m_ClTasName);
}

void CTas::ConPlay(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->PlayOnServer(); }
void CTas::ConPlayStop(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->StopPlayback("stopped"); }
void CTas::ConUndo(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Undo(); }
void CTas::ConRedo(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->Redo(); }
void CTas::ConBindDefaults(IConsole::IResult *pResult, void *pUserData) { ((CTas *)pUserData)->BindDefaults(); }

void CTas::OnConsoleInit()
{
	Console()->Register("tas_track", "i[1-based track, 0 follows cl_dummy]", CFGFLAG_CLIENT, [](IConsole::IResult *r,void *data) {
		auto *p=static_cast<CTas *>(data); const int Track=r->GetInteger(0)-1;
		if(Track < -1 || Track >= p->m_NumTracks) { p->SetStatus("No such TAS track"); return; }
		p->m_RecordSlot=Track; p->ClearLatches();
		p->SetStatus("TAS recording track selected");
	},this,"Select a local TAS tee, including manager dummies");
	Console()->Register("tas_dummy_spawn", "i[manager slot]", CFGFLAG_CLIENT, [](IConsole::IResult *r,void *data) {
		auto *p=static_cast<CTas *>(data); const int Slot=r->GetInteger(0);
		if(Slot<1 || Slot>MIO_DUMMY_LIMIT) { p->SetStatus("Invalid manager slot"); return; }
		p->Client()->DummyManagerConnect(Slot);
		p->SetStatus("Manager dummy connecting; restart TAS after it enters the map to include its track");
	},this,"Connect a manager dummy for the next TAS run");
	Console()->Register("tas_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
		auto *p = static_cast<CTas *>(pData);
		char Line[384];
		str_format(Line, sizeof(Line), "state=%d tick=%d length=%d play-start=%d predicted=%d max-desync=%d corrected=%d status=%s", p->m_State, p->m_Tick, p->RunLength(), p->m_PlayStartTick, p->Client()->PredGameTick(g_Config.m_ClDummy), p->PlaybackDesync(), p->NumCorrected(), p->m_aStatus);
		p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas/status", Line);
		for(int Slot = 0; Slot < p->m_NumTracks; ++Slot)
		{
			const auto &Track = p->m_aTracks[Slot];
			const int Id = p->RealId(Slot);
			const auto *pChar = Id >= 0 ? p->GameClient()->m_RegularPredictedWorld.GetCharacterById(Id) : nullptr;
			if(!pChar) continue;
			str_format(Line, sizeof(Line), "slot=%d id=%d server-pos=%.2f,%.2f frozen=%d offset=%.2f desync=%.2f render-offset=%.2f", Slot, Id, pChar->Core()->m_Pos.x, pChar->Core()->m_Pos.y, FreezePrediction::Frozen(*pChar), Track.m_CurOffset, Track.m_CurDesync, distance(p->GameClient()->m_aClients[Id].m_Predicted.m_Pos, pChar->Core()->m_Pos));
			p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "tas/track", Line);
		} }, this, "Report native TAS playback synchronization");
	Console()->Register("tas_toggle", "", CFGFLAG_CLIENT, ConToggle, this, "TAS: start / stop");
	Console()->Register("tas_start", "", CFGFLAG_CLIENT, ConStart, this, "TAS: start (on the spawn if cl_tas_from_spawn is 1, with your dummy if cl_tas_dummy is 1)");
	Console()->Register("tas_stop", "", CFGFLAG_CLIENT, ConStop, this, "TAS: stop (the input stays in memory for tas_save)");
	Console()->Register("tas_pause", "?i[paused]", CFGFLAG_CLIENT, ConPause, this, "TAS: pause / unpause");
	Console()->Register("tas_step", "?i[ticks]", CFGFLAG_CLIENT, ConStep, this, "TAS: go forward (default cl_tas_step_ticks)");
	Console()->Register("tas_back", "?i[ticks]", CFGFLAG_CLIENT, ConBack, this, "TAS: go back (default cl_tas_step_ticks)");
	Console()->Register("tas_goto", "i[tick]", CFGFLAG_CLIENT, ConGoto, this, "TAS: go to a tick of the recording");
	Console()->Register("tas_restart", "", CFGFLAG_CLIENT, ConRestart, this, "TAS: go to tick 0");
	Console()->Register("tas_mode", "?i[record]", CFGFLAG_CLIENT, ConMode, this, "TAS: record mode (1) / replay mode (0), toggles without argument");
	Console()->Register("tas_clear", "?s['all']", CFGFLAG_CLIENT, ConClear, this, "TAS: remove the input of this tee after the current tick ('tas_clear all' = of both tees)");
	Console()->Register("tas_speed", "?i[percent]", CFGFLAG_CLIENT, ConSpeed, this, "TAS: speed in percent (1-400)");
	Console()->Register("tas_speed_up", "", CFGFLAG_CLIENT, ConSpeedUp, this, "TAS: faster (1 2 5 10 25 50 75 100 150 200 300 400 %)");
	Console()->Register("tas_speed_down", "", CFGFLAG_CLIENT, ConSpeedDown, this, "TAS: slower");
	Console()->Register("+tas_forward", "", CFGFLAG_CLIENT, ConForward, this, "TAS: hold to go forward");
	Console()->Register("+tas_rewind", "", CFGFLAG_CLIENT, ConRewind, this, "TAS: hold to go back");
	Console()->Register("tas_savestate", "i[slot]", CFGFLAG_CLIENT, ConSaveState, this, "TAS: savestate (slot 1-10)");
	Console()->Register("tas_loadstate", "i[slot]", CFGFLAG_CLIENT, ConLoadState, this, "TAS: load savestate (slot 1-10)");
	Console()->Register("tas_save", "?r[name]", CFGFLAG_CLIENT, ConSave, this, "TAS: save to tas/<map>_<name>.tas");
	Console()->Register("tas_load", "?r[name]", CFGFLAG_CLIENT, ConLoad, this, "TAS: load tas/<map>_<name>.tas");
	Console()->Register("tas_play", "", CFGFLAG_CLIENT, ConPlay, this, "TAS: play the run on the server (both tees if the run has a dummy)");
	Console()->Register("tas_play_stop", "", CFGFLAG_CLIENT, ConPlayStop, this, "TAS: stop the playback on the server");
	Console()->Register("tas_undo", "", CFGFLAG_CLIENT, ConUndo, this, "TAS: undo the last overwrite / delete of the recorded input");
	Console()->Register("tas_redo", "", CFGFLAG_CLIENT, ConRedo, this, "TAS: redo (after tas_undo)");
	Console()->Register("tas_bind_defaults", "", CFGFLAG_CLIENT, ConBindDefaults, this, "TAS: bind the default TAS keys (only keys that are still free)");
}

// FentBot is compiled together with the TAS (no extra entry in CMakeLists.txt needed)
#include "fentbot_impl.h"
