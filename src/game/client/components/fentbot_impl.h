/* (c) DDNet TAS mod. FentBot - offline path finder for the TAS. See fentbot.h for the idea. */
#include "bot_utils.h"
#include "fentbot.h"
#include "tas.h"

#include <base/hash.h>
#include <base/math.h>
#include <base/mem.h>
#include <base/str.h>
#include <base/time.h>

#include <engine/graphics.h>
#include <engine/shared/config.h>
#include <engine/shared/protocol.h>
#include <engine/textrender.h>

#include <game/client/gameclient.h>
#include <game/client/pickup_data.h>
#include <game/client/prediction/entities/character.h>
#include <game/client/prediction/entities/pickup.h>
#include <game/client/prediction/freeze_utils.h>
#include <game/collision.h>
#include <game/mapitems.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <queue>
#include <unordered_map>

namespace
{
constexpr float FB_INF = 1e9f;
constexpr float FB_PI = 3.14159265358979f;

bool FB_IsFreezeTile(int Index)
{
	return Index == TILE_FREEZE || Index == TILE_DFREEZE || Index == TILE_LFREEZE;
}

uint64_t FB_Mix(uint64_t h, int64_t v)
{
	h ^= (uint64_t)v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
	return h;
}

// FreezePrediction::Touches deliberately samples a two-pixel margin around the
// swept segment. During Fent search this is the hottest safety check: a tee
// normally remains in one or two map cells during a tick, so most of those
// samples query the same tile again. Keep the exact sampling and switch-layer
// semantics, but evaluate every distinct tile index only once per sweep.
bool FB_TouchesFreeze(CGameWorld &World, int ClientId, vec2 From, vec2 To)
{
	CCollision *pCollision = World.Collision();
	CCharacter *pChar = World.GetCharacterById(ClientId);
	const auto &Switchers = World.Switchers();
	int aSeen[64];
	int NumSeen = 0;
	auto TestIndex = [&](int Index) {
		if(Index < 0)
			return false;
		for(int i = 0; i < NumSeen; ++i)
			if(aSeen[i] == Index)
				return false;
		if(NumSeen < (int)std::size(aSeen))
			aSeen[NumSeen++] = Index;
		if(FreezePrediction::Tile(pCollision->GetTileIndex(Index)) || FreezePrediction::Tile(pCollision->GetFrontTileIndex(Index)))
			return true;
		if(!FreezePrediction::Tile(pCollision->GetSwitchType(Index)))
			return false;
		const int Number = pCollision->GetSwitchNumber(Index);
		if(Number == 0 || !pChar || Number >= (int)Switchers.size())
			return true;
		const int Team = pChar->Team();
		return Team != TEAM_SUPER && Switchers[Number].m_aStatus[Team];
	};
	auto TestPos = [&](vec2 Pos) { return TestIndex(pCollision->GetPureMapIndex(Pos)); };

	if(TestPos(From) || TestPos(To))
		return true;
	for(const int Index : pCollision->GetMapIndices(From, To))
		if(TestIndex(Index))
			return true;
	constexpr float Margin = 2.f;
	const vec2 aOffsets[] = {vec2(0, 0), vec2(-Margin, 0), vec2(Margin, 0), vec2(0, -Margin), vec2(0, Margin), vec2(-Margin, -Margin), vec2(Margin, -Margin), vec2(-Margin, Margin), vec2(Margin, Margin)};
	const int Steps = std::clamp((int)std::ceil(distance(From, To) / 4.f), 1, 256);
	for(int Step = 0; Step <= Steps; ++Step)
		for(const vec2 Offset : aOffsets)
			if(TestPos(mix(From, To, (float)Step / Steps) + Offset))
				return true;
	return false;
}
} // namespace

// =============================================================================================
// CFentPlanner
// =============================================================================================

// ---------------- thread pool ----------------

void CFentPool::Resize(int NumThreads)
{
	NumThreads = std::clamp(NumThreads, 1, 32);
	if(NumThreads == Size())
		return;
	{
		std::lock_guard<std::mutex> Lock(m_Mutex);
		m_Quit = true;
	}
	m_WakeCv.notify_all();
	for(std::thread &Thread : m_vThreads)
		Thread.join();
	m_vThreads.clear();
	m_Quit = false;
	const unsigned Generation = m_Generation;
	for(int i = 1; i < NumThreads; i++)
		m_vThreads.emplace_back([this, i, Generation]() { HelperMain(i, Generation); });
}

void CFentPool::Work(int Thread)
{
	while(true)
	{
		const int Item = m_NextItem.fetch_add(1);
		if(Item >= m_NumItems)
			break;
		(*m_pFn)(Item, Thread);
	}
}

void CFentPool::HelperMain(int Thread, unsigned Seen)
{
	// Seen = the generation when the helper was created: it must not run an old (finished) job
	// (that decremented m_Active below 0 and Run could wait forever)
	std::unique_lock<std::mutex> Lock(m_Mutex);
	while(true)
	{
		m_WakeCv.wait(Lock, [&]() { return m_Quit || m_Generation != Seen; });
		if(m_Quit)
			return;
		Seen = m_Generation;
		Lock.unlock();
		Work(Thread);
		Lock.lock();
		if(--m_Active == 0)
			m_DoneCv.notify_all();
	}
}

void CFentPool::Run(int NumItems, const std::function<void(int, int)> &Fn)
{
	if(NumItems <= 0)
		return;
	if(m_vThreads.empty() || NumItems == 1)
	{
		for(int i = 0; i < NumItems; i++)
			Fn(i, 0);
		return;
	}
	{
		std::lock_guard<std::mutex> Lock(m_Mutex);
		m_pFn = &Fn;
		m_NumItems = NumItems;
		m_NextItem.store(0);
		m_Active = (int)m_vThreads.size();
		m_Generation++;
	}
	m_WakeCv.notify_all();
	Work(0);
	std::unique_lock<std::mutex> Lock(m_Mutex);
	m_DoneCv.wait(Lock, [&]() { return m_Active == 0; });
	m_pFn = nullptr;
}

// ---------------- planner ----------------

CFentPlanner::CFentPlanner() = default;
CFentPlanner::~CFentPlanner()
{
	Stop();
}

float CFentPlanner::RandFloat(unsigned &Rng)
{
	Rng ^= Rng << 13;
	Rng ^= Rng >> 17;
	Rng ^= Rng << 5;
	return (Rng & 0xffffff) / (float)0x1000000;
}

std::unique_ptr<CGameWorld> CFentPlanner::NewWorld()
{
	if(!m_vpFreeWorlds.empty())
	{
		std::unique_ptr<CGameWorld> pWorld = std::move(m_vpFreeWorlds.back());
		m_vpFreeWorlds.pop_back();
		return pWorld;
	}
	return std::make_unique<CGameWorld>();
}

// ---------------- map ----------------

void CFentPlanner::AnalyzeMap()
{
	CCollision *pCollision = m_pCollision;
	m_Width = pCollision->GetWidth();
	m_Height = pCollision->GetHeight();
	const int NumCells = m_Width * m_Height;
	m_vCells.assign(NumCells, CELL_AIR);
	m_vFinish.assign(NumCells, 0);
	m_vMapPickups.clear();
	for(int i = 0; i < NumCells; i++)
	{
		const int Game = pCollision->GetTileIndex(i);
		const int Front = pCollision->GetFrontTileIndex(i);
		if(Game == TILE_SOLID || Game == TILE_NOHOOK)
			m_vCells[i] = CELL_SOLID;
		else if(Game == TILE_DEATH || Front == TILE_DEATH)
			m_vCells[i] = CELL_DEATH;
		else if(pCollision->IsTeleport(i) || pCollision->IsEvilTeleport(i) || pCollision->IsCheckTeleport(i) || pCollision->IsCheckEvilTeleport(i))
			m_vCells[i] = CELL_TELE;
		else if(FB_IsFreezeTile(Game) || FB_IsFreezeTile(Front))
			m_vCells[i] = CELL_FREEZE;
		if(Game == TILE_FINISH || Front == TILE_FINISH)
			m_vFinish[i] = 1;

		// weapons / shields of the map (to keep the near ones in the simulation worlds)
		for(int Raw : {Game, Front})
		{
			const int Index = Raw - ENTITY_OFFSET;
			int Type = -1, SubType = 0;
			switch(Index)
			{
			case ENTITY_ARMOR_1: Type = POWERUP_ARMOR; break;
			case ENTITY_ARMOR_SHOTGUN: Type = POWERUP_ARMOR_SHOTGUN; break;
			case ENTITY_ARMOR_GRENADE: Type = POWERUP_ARMOR_GRENADE; break;
			case ENTITY_ARMOR_NINJA: Type = POWERUP_ARMOR_NINJA; break;
			case ENTITY_ARMOR_LASER: Type = POWERUP_ARMOR_LASER; break;
			case ENTITY_WEAPON_SHOTGUN: Type = POWERUP_WEAPON; SubType = WEAPON_SHOTGUN; break;
			case ENTITY_WEAPON_GRENADE: Type = POWERUP_WEAPON; SubType = WEAPON_GRENADE; break;
			case ENTITY_WEAPON_LASER: Type = POWERUP_WEAPON; SubType = WEAPON_LASER; break;
			case ENTITY_POWERUP_NINJA: Type = POWERUP_NINJA; SubType = WEAPON_NINJA; break;
			default: break;
			}
			if(Type >= 0 && m_vMapPickups.size() < 2000)
				m_vMapPickups.push_back({vec2((i % m_Width) * 32.0f + 16.0f, (i / m_Width) * 32.0f + 16.0f), Type, SubType});
		}
	}

	// distance to the nearest freeze / death tile in tiles (capped)
	constexpr float Cap = 10.0f;
	m_vFreezeDist.assign(NumCells, Cap);
	using TItem = std::pair<float, int>;
	std::priority_queue<TItem, std::vector<TItem>, std::greater<>> Queue;
	for(int i = 0; i < NumCells; i++)
		if(m_vCells[i] == CELL_FREEZE || m_vCells[i] == CELL_DEATH)
		{
			m_vFreezeDist[i] = 0.0f;
			Queue.emplace(0.0f, i);
		}
	static const int s_aDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
	static const int s_aDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
	while(!Queue.empty())
	{
		const auto [Dist, Cell] = Queue.top();
		Queue.pop();
		if(Dist > m_vFreezeDist[Cell])
			continue;
		const int x = Cell % m_Width, y = Cell / m_Width;
		for(int k = 0; k < 8; k++)
		{
			const int Nx = x + s_aDx[k], Ny = y + s_aDy[k];
			if(Nx < 0 || Ny < 0 || Nx >= m_Width || Ny >= m_Height)
				continue;
			const int Next = Ny * m_Width + Nx;
			const float NewDist = Dist + (k < 4 ? 1.0f : 1.4142f);
			if(NewDist < m_vFreezeDist[Next])
			{
				m_vFreezeDist[Next] = NewDist;
				Queue.emplace(NewDist, Next);
			}
		}
	}
	m_FieldGoalType = -1;
}

void CFentPlanner::BuildField()
{
	const int GoalType = m_Params.m_GoalType == GOAL_POINT ? GOAL_POINT : GOAL_FINISH;
	int GoalCell = -1;
	if(GoalType == GOAL_POINT)
	{
		GoalCell = CellIndex(m_Params.m_Point);
		// the point is inside a wall: take the nearest free cell
		if(GoalCell >= 0 && m_vCells[GoalCell] == CELL_SOLID)
		{
			const int Cx = GoalCell % m_Width, Cy = GoalCell / m_Width;
			int Best = -1;
			float BestDist = FB_INF;
			for(int y = Cy - 3; y <= Cy + 3; y++)
				for(int x = Cx - 3; x <= Cx + 3; x++)
					if(x >= 0 && y >= 0 && x < m_Width && y < m_Height && m_vCells[y * m_Width + x] == CELL_AIR)
					{
						const float d = (float)((x - Cx) * (x - Cx) + (y - Cy) * (y - Cy));
						if(d < BestDist)
						{
							BestDist = d;
							Best = y * m_Width + x;
						}
					}
			GoalCell = Best;
		}
	}
	if(GoalType == m_FieldGoalType && GoalCell == m_FieldGoalCell && m_Params.m_FreezeCost == m_FieldFreezeCost && (int)m_vField.size() == m_Width * m_Height)
		return;
	m_FieldGoalType = GoalType;
	m_FieldGoalCell = GoalCell;
	m_FieldFreezeCost = m_Params.m_FreezeCost;

	const int NumCells = m_Width * m_Height;
	m_vField.assign(NumCells, FB_INF);
	using TItem = std::pair<float, int>;
	std::priority_queue<TItem, std::vector<TItem>, std::greater<>> Queue;
	if(GoalType == GOAL_POINT)
	{
		if(GoalCell >= 0)
		{
			m_vField[GoalCell] = 0.0f;
			Queue.emplace(0.0f, GoalCell);
		}
	}
	else
		for(int i = 0; i < NumCells; i++)
			if(m_vFinish[i] && m_vCells[i] != CELL_SOLID)
			{
				m_vField[i] = 0.0f;
				Queue.emplace(0.0f, i);
			}

	auto Passable = [&](int x, int y) {
		if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
			return false;
		const int c = m_vCells[y * m_Width + x];
		return c == CELL_AIR;
	};
	static const int s_aDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
	static const int s_aDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
	while(!Queue.empty())
	{
		const auto [Dist, Cell] = Queue.top();
		Queue.pop();
		if(Dist > m_vField[Cell])
			continue;
		const int x = Cell % m_Width, y = Cell / m_Width;
		for(int k = 0; k < 8; k++)
		{
			const int Nx = x + s_aDx[k], Ny = y + s_aDy[k];
			if(!Passable(Nx, Ny))
				continue;
			if(k >= 4 && (!Passable(x + s_aDx[k], y) || !Passable(x, y + s_aDy[k])))
				continue; // no corner cutting
			const int Next = Ny * m_Width + Nx;
			float Cost = k < 4 ? 1.0f : 1.4142f;
			if(m_vCells[Next] == CELL_FREEZE)
				Cost += m_Params.m_FreezeCost;
			else if(m_vFreezeDist[Next] < 1.5f)
				Cost *= 1.05f;
			const float NewDist = Dist + Cost;
			if(NewDist < m_vField[Next])
			{
				m_vField[Next] = NewDist;
				Queue.emplace(NewDist, Next);
			}
		}
	}
}

int CFentPlanner::CellIndex(vec2 Pos) const
{
	const int x = (int)std::floor(Pos.x / 32.0f), y = (int)std::floor(Pos.y / 32.0f);
	if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
		return -1;
	return y * m_Width + x;
}

float CFentPlanner::FieldAt(vec2 Pos) const
{
	if(m_vField.empty())
		return FB_INF;
	const float Fx = Pos.x / 32.0f - 0.5f, Fy = Pos.y / 32.0f - 0.5f;
	const int X0 = (int)std::floor(Fx), Y0 = (int)std::floor(Fy);
	const float Tx = Fx - X0, Ty = Fy - Y0;
	float Sum = 0.0f, Weight = 0.0f;
	for(int j = 0; j < 2; j++)
		for(int i = 0; i < 2; i++)
		{
			const int x = X0 + i, y = Y0 + j;
			if(x < 0 || y < 0 || x >= m_Width || y >= m_Height)
				continue;
			const float Value = m_vField[y * m_Width + x];
			if(Value >= FB_INF * 0.5f)
				continue;
			const float W = (i ? Tx : 1.0f - Tx) * (j ? Ty : 1.0f - Ty);
			Sum += Value * W;
			Weight += W;
		}
	if(Weight > 0.05f)
		return Sum / Weight;
	const int Cell = CellIndex(Pos);
	if(Cell < 0)
		return FB_INF;
	const int Cx = Cell % m_Width, Cy = Cell / m_Width;
	float Best = FB_INF;
	for(int y = Cy - 1; y <= Cy + 1; y++)
		for(int x = Cx - 1; x <= Cx + 1; x++)
			if(x >= 0 && y >= 0 && x < m_Width && y < m_Height)
				Best = std::min(Best, m_vField[y * m_Width + x] + 1.5f);
	return Best;
}

vec2 CFentPlanner::FieldGradient(vec2 Pos) const
{
	const float H = 10.0f;
	const float Dx = FieldAt(Pos + vec2(H, 0)) - FieldAt(Pos - vec2(H, 0));
	const float Dy = FieldAt(Pos + vec2(0, H)) - FieldAt(Pos - vec2(0, H));
	if(std::fabs(Dx) > 1e5f || std::fabs(Dy) > 1e5f)
		return vec2(0, 0);
	const vec2 Dir = vec2(-Dx, -Dy);
	const float Len = length(Dir);
	return Len > 1e-4f ? Dir / Len : vec2(0, 0);
}

float CFentPlanner::FreezeDistAt(vec2 Pos) const
{
	const int Cell = CellIndex(Pos);
	return Cell < 0 ? 0.0f : m_vFreezeDist[Cell];
}

bool CFentPlanner::IsGoal(vec2 PrevPos, vec2 Pos) const
{
	if(m_Params.m_GoalType == GOAL_POINT)
	{
		// distance of the point to the moved segment
		const vec2 d = Pos - PrevPos;
		const float Len2 = dot(d, d);
		float t = Len2 > 1e-4f ? dot(m_Params.m_Point - PrevPos, d) / Len2 : 1.0f;
		t = std::clamp(t, 0.0f, 1.0f);
		return distance(PrevPos + d * t, m_Params.m_Point) <= m_Params.m_GoalRadius;
	}
	for(int k = 1; k <= 4; k++)
	{
		const int Cell = CellIndex(mix(PrevPos, Pos, k / 4.0f));
		if(Cell >= 0 && m_vFinish[Cell])
			return true;
	}
	if(m_Params.m_GoalType == GOAL_PROGRESS && FieldAt(Pos) <= m_StartDist - m_Params.m_ProgressTiles)
		return true;
	return false;
}

// ---------------- search ----------------

bool CFentPlanner::Start(CCollision *pCollision, CGameWorld &Root, int LocalId, const CNetObj_PlayerInput &PrevNorm, const int *pBase, const SParams &Params)
{
	Stop();
	m_vNodes.clear();
	m_vInputs.clear();
	m_vNodePath.clear();
	m_FoundGoal = false;
	m_ResultNode = 0;
	m_NumSims = 0;
	m_PubTick = 0;
	m_PubNodes = 0;
	m_PubElapsedMs = 0.0f;
	{
		std::lock_guard<std::mutex> Lock(m_PubMutex);
		m_vPubBeam.clear();
		m_vPubBestPath.clear();
	}
	m_aStopReason[0] = '\0';
	if(!pCollision || pCollision->GetWidth() <= 0)
	{
		str_copy(m_aStopReason, "no map");
		return false;
	}
	if(m_pCollision != pCollision || m_Width != pCollision->GetWidth() || m_Height != pCollision->GetHeight() || m_vCells.empty())
	{
		m_pCollision = pCollision;
		AnalyzeMap();
	}
	if(Params.m_GoalType == GOAL_POINT && FreezePrediction::At(Root, LocalId, Params.m_Point))
	{
		str_copy(m_aStopReason, "target is inside freeze");
		return false;
	}
	m_Params = Params;
	m_Params.m_Beam = std::clamp(m_Params.m_Beam, 2, 1000);
	m_Params.m_Branch = std::clamp(m_Params.m_Branch, 8, 200);
	m_Params.m_Segment = std::clamp(m_Params.m_Segment, 3, 50);
	BuildField();

	m_LocalId = LocalId;
	for(int i = 0; i < 3; i++)
		m_aBase[i] = pBase ? pBase[i] : 0;
	CCharacter *pChar = Root.GetCharacterById(LocalId);
	if(!pChar)
	{
		str_copy(m_aStopReason, "no tee");
		return false;
	}
	const vec2 Pos = pChar->Core()->m_Pos;
	if(FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(Root, LocalId, Pos, Pos))
	{
		str_copy(m_aStopReason, "start is frozen or touches freeze");
		return false;
	}
	m_StartDist = FieldAt(Pos);
	if(IsGoal(Pos, Pos))
	{
		str_copy(m_aStopReason, "already at goal; existing run kept");
		return false;
	}
	if(m_StartDist >= FB_INF * 0.5f)
	{
		str_copy(m_aStopReason, Params.m_GoalType == GOAL_POINT ? "the point can't be reached from here (walls)" : "no finish reachable from here");
		return false;
	}

	SNode RootNode;
	RootNode.m_Pos = Pos;
	RootNode.m_Dist = m_StartDist;
	m_vNodes.push_back(RootNode);

	SBeamEntry Entry;
	Entry.m_Node = 0;
	Entry.m_pWorld = NewWorld();
	BotDetachedCopy(*Entry.m_pWorld, Root, true);
	Entry.m_pWorld->m_LocalClientId = LocalId;
	Entry.m_pWorld->m_WorldConfig.m_PredictFreeze = true;
	Entry.m_pWorld->m_WorldConfig.m_PredictTiles = true;
	Entry.m_pWorld->m_WorldConfig.m_PredictEvents = false;
	if(m_Params.m_LocalizePickups)
		Localize(*Entry.m_pWorld, Pos);
	Entry.m_Prev = PrevNorm;
	m_vBeam.clear();
	m_vBeam.push_back(std::move(Entry));
	m_vChildren.clear();

	m_Tick = 0;
	m_LastPublish = 0;
	m_BestDist = m_StartDist;
	m_PubBestDist = m_StartDist;
	m_BestScore = FB_INF;
	m_BestNode = 0;
	m_LastImproveTick = 0;
	m_Stagnating = false;
	m_ElapsedMs = 0.0f;
	m_Rng = 0x12345u ^ (unsigned)(Pos.x * 7.0f) ^ ((unsigned)Pos.y << 8);

	// threads: the pool (helpers) + one data block (simulation world, children) per thread
	int Threads = m_Params.m_Threads;
	if(Threads <= 0)
		Threads = std::clamp((int)std::thread::hardware_concurrency() - 2, 1, 8);
	Threads = std::clamp(Threads, 1, 32);
	m_Pool.Resize(Threads);
	while((int)m_vpThreadData.size() < Threads)
		m_vpThreadData.push_back(std::make_unique<SThreadData>());
	for(int i = 0; i < (int)m_vpThreadData.size(); i++)
		m_vpThreadData[i]->m_Rng = m_Rng * 2654435761u + (unsigned)i * 40503u + 1u;

	m_Running = true;
	m_Cancel = false;
	m_Busy.store(true, std::memory_order_release);
	m_SearchThread = std::thread([this]() { SearchMain(); });
	return true;
}

void CFentPlanner::ReleaseBeam()
{
	for(SBeamEntry &Entry : m_vBeam)
		if(Entry.m_pWorld)
			m_vpFreeWorlds.push_back(std::move(Entry.m_pWorld));
	m_vBeam.clear();
	m_vChildren.clear();
	if(m_vpFreeWorlds.size() > 256)
		m_vpFreeWorlds.resize(256);
}

void CFentPlanner::Stop()
{
	// cancel the search thread (it stops within one simulation per thread) and wait for it
	m_Cancel = true;
	if(m_SearchThread.joinable())
		m_SearchThread.join();
	m_Cancel = false;
	m_Running = false;
	m_Busy.store(false, std::memory_order_release);
	ReleaseBeam();
}

void CFentPlanner::Finish(const char *pReason)
{
	str_copy(m_aStopReason, pReason);
	if(!m_FoundGoal)
		m_ResultNode = m_BestNode;
	m_Running = false;
}

int CFentPlanner::ResultTicks() const
{
	if(m_ResultNode <= 0 || m_ResultNode >= (int)m_vNodes.size())
		return 0;
	return m_vNodes[m_ResultNode].m_Tick;
}

void CFentPlanner::Localize(CGameWorld &World, vec2 Center)
{
	constexpr float Radius = 800.0f;
	CEntity *pNext = nullptr;
	for(CEntity *pEnt = World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pNext)
	{
		pNext = pEnt->TypeNext();
		if(distance(pEnt->GetPos(), Center) > Radius + 100.0f)
			pEnt->Destroy();
	}
	// DDRace pickups never disappear, so the ones that come into range can simply be added again
	for(size_t i = 0; i < m_vMapPickups.size(); i++)
	{
		const SMapPickup &Pickup = m_vMapPickups[i];
		if(distance(Pickup.m_Pos, Center) > Radius)
			continue;
		bool Exists = false;
		for(CEntity *pEnt = World.FindFirst(CGameWorld::ENTTYPE_PICKUP); pEnt; pEnt = pEnt->TypeNext())
			if(distance(pEnt->GetPos(), Pickup.m_Pos) < 20.0f)
			{
				Exists = true;
				break;
			}
		if(Exists)
			continue;
		CPickupData Data;
		Data.m_Pos = Pickup.m_Pos;
		Data.m_Type = Pickup.m_Type;
		Data.m_Subtype = Pickup.m_SubType;
		Data.m_SwitchNumber = 0;
		Data.m_Flags = 0;
		World.InsertEntity(new CPickup(&World, 2000000 + (int)i, &Data), true);
	}
}

void CFentPlanner::StepWorld(CGameWorld &World, const CNetObj_PlayerInput &Norm) const
{
	// same as CTas::StepWorld (same order as CGameClient::OnPredict)
	CNetObj_PlayerInput In = Norm;
	In.m_Fire = (Norm.m_Fire + m_aBase[0]) & INPUT_STATE_MASK;
	In.m_NextWeapon = (Norm.m_NextWeapon + m_aBase[1]) & INPUT_STATE_MASK;
	In.m_PrevWeapon = (Norm.m_PrevWeapon + m_aBase[2]) & INPUT_STATE_MASK;
	CCharacter *pChar = World.GetCharacterById(m_LocalId);
	if(pChar)
		pChar->OnDirectInput(&In);
	World.m_GameTick++;
	if(pChar)
		pChar->OnPredictedInput(&In);
	World.Tick();
}

bool CFentPlanner::CanStopSafely(CGameWorld &World, const CNetObj_PlayerInput &Last) const
{
	return FreezePrediction::SafeAfterRelease(World, m_LocalId, Last, [this](CGameWorld &Check, const CNetObj_PlayerInput &Input, int) { if(m_Cancel) return false; StepWorld(Check, Input); return true; });
}

void CFentPlanner::BuildInput(const SAction &Action, int t, const CCharacter *pChar, CNetObj_PlayerInput &Io) const
{
	// Io = the previous input, becomes the input of tick t
	const bool FireHeld = ((Io.m_Fire + m_aBase[0]) & 1) != 0;
	if(Action.m_Frozen)
	{
		Io.m_Direction = 0;
		Io.m_Jump = 0;
		Io.m_Hook = 0;
		if(FireHeld)
			Io.m_Fire++;
		return;
	}
	Io.m_Direction = Action.m_Dir;
	Io.m_Jump = (Action.m_Jump && t == 0) ? 1 : 0;
	switch(Action.m_Hook)
	{
	case AHOOK_RELEASE:
		Io.m_Hook = 0;
		break;
	case AHOOK_HOLD:
		Io.m_Hook = 1;
		break;
	default: // AHOOK_NEW
		if(Action.m_NeedRelease && t == 0)
			Io.m_Hook = 0;
		else
			Io.m_Hook = 1;
		if(pChar->Core()->m_HookState != HOOK_GRABBED)
		{
			Io.m_TargetX = (int)(std::cos(Action.m_HookAngle) * 1024.0f);
			Io.m_TargetY = (int)(std::sin(Action.m_HookAngle) * 1024.0f);
		}
		break;
	}
	if(Action.m_Weapon >= 0)
	{
		// switch, press, release
		if(t == 0)
		{
			Io.m_WantedWeapon = Action.m_Weapon + 1;
			if(FireHeld)
				Io.m_Fire++;
		}
		else if(t == 1)
		{
			if(!FireHeld)
				Io.m_Fire++;
			Io.m_TargetX = (int)(std::cos(Action.m_FireAngle) * 1024.0f);
			Io.m_TargetY = (int)(std::sin(Action.m_FireAngle) * 1024.0f);
		}
		else if(FireHeld)
			Io.m_Fire++;
	}
	else if(FireHeld)
		Io.m_Fire++;
	if(Io.m_TargetX == 0 && Io.m_TargetY == 0)
		Io.m_TargetX = 1;
}

void CFentPlanner::GenerateActions(CCharacter *pChar, const CNetObj_PlayerInput &Prev, std::vector<SAction> &vActions, unsigned &Rng) const
{
	vActions.clear();
	const CCharacterCore *pCore = pChar->Core();
	if(pChar->m_FreezeTime > 0 || pCore->m_DeepFrozen)
	{
		SAction Frozen;
		Frozen.m_Frozen = true;
		vActions.push_back(Frozen);
		return;
	}
	const vec2 Pos = pCore->m_Pos;
	const vec2 Vel = pCore->m_Vel;
	vec2 Grad = FieldGradient(Pos);
	if(Grad == vec2(0.0f, 0.0f))
		Grad = vec2(0.0f, -1.0f);
	const int GoalSign = Grad.x > 0.2f ? 1 : (Grad.x < -0.2f ? -1 : 0);
	std::vector<int> vDirs;
	for(int d : {GoalSign, 0, 1, -1})
		if(std::find(vDirs.begin(), vDirs.end(), d) == vDirs.end())
			vDirs.push_back(d);
	const bool Grounded = pChar->IsGrounded();
	const bool CanJump = Grounded || !(pCore->m_Jumped & 2);
	const int HookState = pCore->m_HookState;
	const bool HookBusy = HookState != HOOK_IDLE || Prev.m_Hook;
	const bool Hooked = HookState == HOOK_GRABBED || HookState == HOOK_FLYING;
	const int Branch = m_Params.m_Branch;
	CCollision *pCollision = m_pCollision;

	// 1. basic moves
	for(int d : vDirs)
		for(int Jump = 0; Jump < 2; Jump++)
		{
			if(Jump && !CanJump)
				continue;
			for(int Hook : {(int)AHOOK_RELEASE, (int)AHOOK_HOLD})
			{
				// holding from idle fires a hook at the last aim: only useful when the hook is already out
				if(Hook == AHOOK_HOLD && !Hooked && !Prev.m_Hook)
					continue;
				SAction A;
				A.m_Dir = (int8_t)d;
				A.m_Jump = Jump;
				A.m_Hook = (int8_t)Hook;
				vActions.push_back(A);
			}
		}

	// 2. new hooks at angles that grab hookable ground
	std::vector<std::pair<float, float>> vHook; // (rating, angle)
	const vec2 From = Pos + Vel;
	// A failed coarse expansion retries with a wider branch; spend its extra
	// budget on finer hook angles too, rather than repeating the same 80 rays.
	const int Rays = std::clamp(m_Params.m_Branch * 2, 80, 240);
	for(int k = 0; k < Rays; k++)
	{
		const float Angle = k * 2.0f * FB_PI / float(Rays);
		const vec2 Dir(std::cos(Angle), std::sin(Angle));
		vec2 Col;
		if(pCollision->IntersectLineTeleHook(From, From + Dir * (m_Params.m_HookLength - 4.0f), &Col, nullptr) != TILE_SOLID)
			continue;
		const float Rating = dot(Dir, Grad) + 0.45f * -Dir.y + RandFloat(Rng) * 0.35f;
		vHook.emplace_back(Rating, Angle);
	}
	std::sort(vHook.begin(), vHook.end(), [](const auto &A, const auto &B) { return A.first > B.first; });
	auto AddHook = [&](size_t i, int d, bool Jump) {
		SAction A;
		A.m_Dir = (int8_t)d;
		A.m_Jump = Jump && CanJump;
		A.m_Hook = AHOOK_NEW;
		A.m_NeedRelease = HookBusy;
		A.m_HookAngle = vHook[i].second;
		vActions.push_back(A);
	};
	std::vector<size_t> vTopHooks;
	auto KeepHook = [&](size_t i) {
		for(const size_t Previous : vTopHooks)
		{
			const float Delta = std::abs(std::remainder(vHook[i].second - vHook[Previous].second, 2.f * FB_PI));
			if(Delta < .18f)
				return;
		}
		vTopHooks.push_back(i);
	};
	if(!vHook.empty())
		KeepHook(0);
	// Keep upward and backward anchors, rather than six nearby rays on one wall.
	for(int Side = 0; Side < 3; ++Side)
		for(size_t i = 0; i < vHook.size(); ++i)
		{
			const vec2 Dir(std::cos(vHook[i].second), std::sin(vHook[i].second));
			if((Side == 0 && Dir.y < -.5f) || (Side == 1 && Dir.x < -.5f) || (Side == 2 && Dir.x > .5f))
			{
				KeepHook(i);
				break;
			}
		}
	for(size_t i = 0; i < vHook.size() && vTopHooks.size() < 6; ++i)
		KeepHook(i);
	std::vector<int> vHookDirs;
	for(int d : {GoalSign, 0, GoalSign != 0 ? -GoalSign : 1, -1})
		if(std::find(vHookDirs.begin(), vHookDirs.end(), d) == vHookDirs.end() && vHookDirs.size() < 3)
			vHookDirs.push_back(d);
	for(const size_t i : vTopHooks)
		for(int d : vHookDirs)
			AddHook(i, d, false);
	for(const size_t i : vTopHooks)
		AddHook(i, GoalSign, true);

	// 3. weapons
	if(m_Params.m_Weapons)
	{
		const vec2 WantedPush = normalize(Grad + vec2(0.0f, -0.6f));
		const int HookKeep = (Hooked && Prev.m_Hook) ? AHOOK_HOLD : AHOOK_RELEASE;
		auto AddWeaponShots = [&](int Weapon, float Range, int Count, int Mode) {
			if(!pChar->GetWeaponGot(Weapon))
				return;
			std::vector<std::pair<float, float>> vAngles;
			for(int k = 0; k < 24; k++)
			{
				const float Angle = k * 2.0f * FB_PI / 24.0f;
				const vec2 Dir(std::cos(Angle), std::sin(Angle));
				vec2 Hit;
				if(!pCollision->IntersectLine(Pos, Pos + Dir * Range, &Hit, nullptr))
					continue;
				float Rating;
				if(Mode == 0) // grenade: the explosion pushes away from the wall we shoot at
					Rating = dot(-Dir, WantedPush) + (Range - distance(Pos, Hit)) / (2.0f * Range);
				else if(Mode == 1) // shotgun
					Rating = dot(Dir, Grad) * 0.5f + RandFloat(Rng);
				else // laser: bounce back onto us (unfreeze), any wall
					Rating = RandFloat(Rng);
				vAngles.emplace_back(Rating, Angle);
			}
			std::sort(vAngles.begin(), vAngles.end(), [](const auto &A, const auto &B) { return A.first > B.first; });
			for(int i = 0; i < std::min<int>(Count, vAngles.size()); i++)
				for(int Jump = 0; Jump < (Mode == 0 ? 2 : 1); Jump++)
				{
					if(Jump && !CanJump)
						continue;
					SAction A;
					A.m_Dir = (int8_t)GoalSign;
					A.m_Jump = Jump;
					A.m_Hook = (int8_t)HookKeep;
					A.m_Weapon = (int8_t)Weapon;
					A.m_FireAngle = vAngles[i].second;
					vActions.push_back(A);
				}
		};
		AddWeaponShots(WEAPON_GRENADE, 170.0f, 3, 0);
		AddWeaponShots(WEAPON_SHOTGUN, 300.0f, 2, 1);
		if(FreezeDistAt(Pos) < 6.0f)
			AddWeaponShots(WEAPON_LASER, 450.0f, 3, 2);
	}

	// 4. more hooks
	for(size_t i = 0; i < std::min<size_t>(vHook.size(), 10); i++)
		if(std::find(vTopHooks.begin(), vTopHooks.end(), i) == vTopHooks.end())
			AddHook(i, GoalSign, false);

	// 5. random exploration (more when the search doesn't get closer any more)
	const int NumRandom = m_Stagnating ? 10 : 3;
	if(m_Stagnating && (int)vActions.size() + NumRandom > Branch)
		vActions.resize(std::max(0, Branch - NumRandom)); // keep room for the random moves
	for(int i = 0; i < NumRandom; i++)
	{
		SAction A;
		A.m_Dir = (int8_t)((int)(RandFloat(Rng) * 3.0f) - 1);
		A.m_Jump = CanJump && RandFloat(Rng) < 0.3f;
		const float r = RandFloat(Rng);
		if(r < 0.4f)
			A.m_Hook = AHOOK_RELEASE;
		else if(r < 0.6f && (Hooked || Prev.m_Hook))
			A.m_Hook = AHOOK_HOLD;
		else
		{
			A.m_Hook = AHOOK_NEW;
			A.m_NeedRelease = HookBusy;
			A.m_HookAngle = RandFloat(Rng) * 2.0f * FB_PI;
		}
		vActions.push_back(A);
	}

	if((int)vActions.size() > Branch)
		vActions.resize(Branch);
}

void CFentPlanner::SimAction(const SBeamEntry &Entry, const SAction &Action, CGameWorld &World, SSimOut *pOut, CNetObj_PlayerInput *pLast,
	std::vector<CNetObj_PlayerInput> *pvInputs, std::vector<vec2> *pvPath)
{
	*pOut = SSimOut();
	m_NumSims++;
	BotDetachedCopy(World, *Entry.m_pWorld, false);
	CCharacter *pChar = World.GetCharacterById(m_LocalId);
	if(!pChar)
	{
		pOut->m_Dead = true;
		return;
	}
	CNetObj_PlayerInput In = Entry.m_Prev;
	vec2 PrevPos = pChar->Core()->m_Pos;
	vec2 Pos = PrevPos;
	bool TestedGoalStop = false;
	for(int t = 0; t < m_Params.m_Segment; t++)
	{
		BuildInput(Action, t, pChar, In);
		StepWorld(World, In);
		if(pvInputs)
			pvInputs->push_back(In);
		pChar = World.GetCharacterById(m_LocalId);
		if(!pChar)
		{
			pOut->m_Dead = true;
			return;
		}
		Pos = pChar->Core()->m_Pos;
		if(pvPath)
			pvPath->push_back(Pos);
		const int Cell = CellIndex(Pos);
		if(Cell < 0 || m_vCells[Cell] == CELL_DEATH || m_vCells[Cell] == CELL_TELE || pChar->Core()->m_DeepFrozen)
		{
			pOut->m_Dead = true;
			return;
		}
		// Freeze is forbidden throughout every candidate, including TAS searches.
		if(FreezePrediction::Frozen(*pChar) || FB_TouchesFreeze(World, m_LocalId, PrevPos, Pos))
		{
			pOut->m_Dead = true;
			return;
		}
		if(!TestedGoalStop && IsGoal(PrevPos, Pos))
		{
			TestedGoalStop = true;
			if(CanStopSafely(World, In))
			{
				pOut->m_GoalTick = t;
				break;
			}
		}
		PrevPos = Pos;
	}
	if(pLast)
		*pLast = In;

	const float Dist = FieldAt(Pos);
	if(Dist >= FB_INF * 0.5f)
	{
		pOut->m_Dead = true;
		return;
	}
	const CCharacterCore *pCore = pChar->Core();
	const vec2 Vel = pCore->m_Vel;
	const vec2 Grad = FieldGradient(Pos);
	const bool Frozen = pChar->m_FreezeTime > 0;
	float Score = Dist * 32.0f - dot(Vel, Grad) * 6.0f;
	if(Frozen)
		Score += 120.0f + pChar->m_FreezeTime * 8.0f;
	if(!(pCore->m_Jumped & 2))
		Score -= 4.0f; // the air jump is still available
	if(m_Params.m_Clearance > 0.0f)
	{
		// keep a bit of distance to freeze: on the server everything is a few px different
		const float FreezeDist = FreezeDistAt(Pos);
		if(FreezeDist < 1.6f)
			Score += (1.6f - FreezeDist) * m_Params.m_Clearance;
		// flying fast towards freeze that is close: dangerous end state
		if(FreezeDist < 3.0f)
		{
			const vec2 Ahead = Pos + Vel * 6.0f;
			if(FreezeDistAt(Ahead) < 0.5f)
				Score += m_Params.m_Clearance * 1.5f;
		}
	}
	if(pOut->m_GoalTick >= 0)
		Score = -1e6f + pOut->m_GoalTick;
	pOut->m_Score = Score;
	pOut->m_Dist = Dist;
	pOut->m_Frozen = Frozen;
	const int HookPhase = pCore->m_HookState == HOOK_FLYING ? 1 : pCore->m_HookState == HOOK_GRABBED ? 2 :
													   0;
	// A cell must retain walking, airborne hooks and held anchors separately.
	pOut->m_Cell = CellIndex(Pos) * 6 + HookPhase * 2 + ((pCore->m_Jumped & 2) != 0);
	const bool Tight = FreezeDistAt(Pos) < 2.5f;
	const float PositionGrid = Tight ? 1.f : 5.f;
	const float VelocityGrid = Tight ? .5f : 1.25f;
	uint64_t Key = 1469598103934665603ull;
	Key = FB_Mix(Key, (int64_t)std::floor(Pos.x / PositionGrid));
	Key = FB_Mix(Key, (int64_t)std::floor(Pos.y / PositionGrid));
	Key = FB_Mix(Key, (int64_t)std::lround(Vel.x / VelocityGrid));
	Key = FB_Mix(Key, (int64_t)std::lround(Vel.y / VelocityGrid));
	Key = FB_Mix(Key, pCore->m_HookState);
	if(pCore->m_HookState == HOOK_FLYING || pCore->m_HookState == HOOK_GRABBED)
	{
		Key = FB_Mix(Key, (int64_t)std::lround(pCore->m_HookPos.x / 4.f));
		Key = FB_Mix(Key, (int64_t)std::lround(pCore->m_HookPos.y / 4.f));
		Key = FB_Mix(Key, (int64_t)std::lround(pCore->m_HookDir.x * 512.f));
		Key = FB_Mix(Key, (int64_t)std::lround(pCore->m_HookDir.y * 512.f));
		Key = FB_Mix(Key, pCore->m_HookTick);
		Key = FB_Mix(Key, pCore->HookedPlayer());
	}
	Key = FB_Mix(Key, pChar->LatestInput()->m_Hook);
	Key = FB_Mix(Key, pCore->m_Jumped & 3);
	Key = FB_Mix(Key, pCore->m_JumpedTotal);
	Key = FB_Mix(Key, pCore->m_ActiveWeapon);
	Key = FB_Mix(Key, pChar->GetReloadTimer());
	Key = FB_Mix(Key, Frozen ? 1 : 0);
	int Weapons = 0;
	for(int w = WEAPON_SHOTGUN; w <= WEAPON_LASER; w++)
		if(pChar->GetWeaponGot(w))
			Weapons |= 1 << w;
	Key = FB_Mix(Key, Weapons);
	pOut->m_Key = Key;
}

bool CFentPlanner::Step(float BudgetMs)
{
	(void)BudgetMs;
	if(!m_Busy.load(std::memory_order_acquire) && m_SearchThread.joinable())
		m_SearchThread.join();
	return m_Busy.load(std::memory_order_acquire);
}

void CFentPlanner::SearchMain()
{
	const int64_t Start = BotNow();
	const int MaxSegment = m_Params.m_Segment;
	while(m_Running && !m_Cancel)
	{
		m_Params.m_Segment = MaxSegment;
		// Six-tick holds cannot steer through tight Gores hook windows.
		// All states at this depth retain the same time horizon.
		for(int i = 0; i < std::min(8, (int)m_vBeam.size()); ++i)
			if(const auto *pChar = m_vBeam[i].m_pWorld->GetCharacterById(m_LocalId))
			{
				const float Clearance = FreezeDistAt(pChar->Core()->m_Pos);
				if(Clearance < 2.5f)
					m_Params.m_Segment = std::min(m_Params.m_Segment, 2);
				else if(Clearance < 4.f)
					m_Params.m_Segment = std::min(m_Params.m_Segment, 3);
			}
		const int Branch = m_Params.m_Branch;
		ExpandDepth();
		if(m_vChildren.empty() && !m_Cancel)
		{
			m_Params.m_Segment = 1;
			m_Params.m_Branch = std::min(200, std::max(96, Branch * 2));
			ExpandDepth();
		}
		m_Params.m_Branch = Branch;
		if(m_Cancel)
			break;
		FinishDepth();
		m_ElapsedMs = (BotNow() - Start) * 1000.0f / BotFreq();
		Publish();
	}
	if(m_Cancel && m_aStopReason[0] == '\0')
		str_copy(m_aStopReason, "stopped");
	m_ElapsedMs = (BotNow() - Start) * 1000.0f / BotFreq();
	Publish(true);
	m_Running = false;
	m_Busy.store(false, std::memory_order_release);
}

// every beam entry is expanded by exactly one thread (copies of a world must not run in parallel:
// CopyWorld writes the child links into the source world)
void CFentPlanner::ExpandDepth()
{
	for(auto &pData : m_vpThreadData)
		pData->m_vChildren.clear();
	m_Pool.Run((int)m_vBeam.size(), [&](int Index, int Thread) {
		if(m_Cancel)
			return;
		SThreadData &Data = *m_vpThreadData[Thread];
		const SBeamEntry &Entry = m_vBeam[Index];
		CCharacter *pChar = Entry.m_pWorld->GetCharacterById(m_LocalId);
		if(!pChar)
			return;
		// Stable per-node randomness, independent of worker scheduling.
		unsigned Rng = m_Rng ^ (unsigned(Entry.m_Node) * 2654435761u) ^ (unsigned(m_Tick) * 2246822519u);
		GenerateActions(pChar, Entry.m_Prev, Data.m_vActions, Rng);
		SSimOut Out;
		for(int ActionOrder = 0; ActionOrder < (int)Data.m_vActions.size(); ++ActionOrder)
		{
			const auto &Action = Data.m_vActions[ActionOrder];
			if(m_Cancel)
				return;
			SimAction(Entry, Action, Data.m_World, &Out, nullptr, nullptr, nullptr);
			if(Out.m_Dead)
				continue;
			SChild Child;
			Child.m_BeamIndex = Index;
			Child.m_ActionOrder = ActionOrder;
			Child.m_Action = Action;
			Child.m_Score = Out.m_Score;
			Child.m_Dist = Out.m_Dist;
			Child.m_Key = Out.m_Key;
			Child.m_Cell = Out.m_Cell;
			Child.m_GoalTick = Out.m_GoalTick;
			Child.m_Frozen = Out.m_Frozen;
			Data.m_vChildren.push_back(Child);
		}
	});
	m_vChildren.clear();
	for(auto &pData : m_vpThreadData)
		m_vChildren.insert(m_vChildren.end(), pData->m_vChildren.begin(), pData->m_vChildren.end());
	// same order every time (the threads finish in random order)
	std::sort(m_vChildren.begin(), m_vChildren.end(), [](const SChild &A, const SChild &B) { return A.m_BeamIndex != B.m_BeamIndex ? A.m_BeamIndex < B.m_BeamIndex : A.m_ActionOrder < B.m_ActionOrder; });
}

void CFentPlanner::Publish(bool Force)
{
	const int64_t Now = BotNow();
	if(!Force && Now - m_LastPublish < BotFreq() / 10)
		return;
	m_LastPublish = Now;
	m_PubTick = m_Tick;
	m_PubNodes = (int)m_vNodes.size();
	m_PubBestDist = m_BestNode > 0 ? m_vNodes[m_BestNode].m_Dist : m_StartDist;
	m_PubElapsedMs = m_ElapsedMs;
	std::vector<vec2> vBeam;
	vBeam.reserve(m_vBeam.size());
	for(const SBeamEntry &Entry : m_vBeam)
		vBeam.push_back(m_vNodes[Entry.m_Node].m_Pos);
	std::vector<vec2> vPath;
	std::vector<int> vChain;
	for(int n = m_BestNode; n > 0 && n < (int)m_vNodes.size(); n = m_vNodes[n].m_Parent)
		vChain.push_back(n);
	if(!m_vNodes.empty())
		vPath.push_back(m_vNodes[0].m_Pos);
	for(auto It = vChain.rbegin(); It != vChain.rend(); ++It)
	{
		const SNode &Node = m_vNodes[*It];
		for(int i = 0; i < Node.m_NumInputs; i += 2)
			vPath.push_back(m_vNodePath[Node.m_FirstInput + i]);
		if(Node.m_NumInputs > 0)
			vPath.push_back(m_vNodePath[Node.m_FirstInput + Node.m_NumInputs - 1]);
	}
	std::lock_guard<std::mutex> Lock(m_PubMutex);
	m_vPubBeam = std::move(vBeam);
	m_vPubBestPath = std::move(vPath);
}

void CFentPlanner::FinishDepth()
{
	const int Segment = m_Params.m_Segment;
	if(m_vChildren.empty())
	{
		Finish("dead end: every move freezes or kills");
		return;
	}

	auto AddNode = [&](const SChild &Child, int Ticks, SBeamEntry *pNewEntry) {
		const SBeamEntry &Parent = m_vBeam[Child.m_BeamIndex];
		SNode Node;
		Node.m_Parent = Parent.m_Node;
		Node.m_FirstInput = (int)m_vInputs.size();
		std::unique_ptr<CGameWorld> pWorld = NewWorld();
		SSimOut Out;
		CNetObj_PlayerInput Last;
		SimAction(Parent, Child.m_Action, *pWorld, &Out, &Last, &m_vInputs, &m_vNodePath);
		// the goal node: only the inputs until the goal was reached
		if((int)m_vInputs.size() - Node.m_FirstInput > Ticks)
		{
			m_vInputs.resize(Node.m_FirstInput + Ticks);
			m_vNodePath.resize(Node.m_FirstInput + Ticks);
		}
		Node.m_NumInputs = (int)m_vInputs.size() - Node.m_FirstInput;
		Node.m_Tick = m_vNodes[Parent.m_Node].m_Tick + Node.m_NumInputs;
		Node.m_Pos = Node.m_NumInputs > 0 ? m_vNodePath.back() : m_vNodes[Parent.m_Node].m_Pos;
		Node.m_Dist = Out.m_Dead ? FB_INF : Out.m_Dist;
		m_vNodes.push_back(Node);
		const int Index = (int)m_vNodes.size() - 1;
		if(pNewEntry)
		{
			pNewEntry->m_Node = Index;
			pNewEntry->m_Prev = Last;
			if(m_Params.m_LocalizePickups)
				Localize(*pWorld, Node.m_Pos);
			pNewEntry->m_pWorld = std::move(pWorld);
		}
		else
			m_vpFreeWorlds.push_back(std::move(pWorld));
		return Index;
	};

	// 1. goal reached?
	int GoalChild = -1;
	for(int i = 0; i < (int)m_vChildren.size(); i++)
		if(m_vChildren[i].m_GoalTick >= 0 && (GoalChild < 0 || m_vChildren[i].m_GoalTick < m_vChildren[GoalChild].m_GoalTick))
			GoalChild = i;
	if(GoalChild >= 0)
	{
		const SChild Child = m_vChildren[GoalChild];
		m_ResultNode = AddNode(Child, Child.m_GoalTick + 1, nullptr);
		m_FoundGoal = true;
		m_BestNode = m_ResultNode;
		m_BestDist = 0.0f;
		m_Tick += Segment;
		Finish("goal reached");
		return;
	}

	// 2. next beam: the best children, similar states merged, only a few per tile (diversity)
	std::vector<int> vOrder(m_vChildren.size());
	for(int i = 0; i < (int)vOrder.size(); i++)
		vOrder[i] = i;
	std::stable_sort(vOrder.begin(), vOrder.end(), [&](int a, int b) { return m_vChildren[a].m_Score < m_vChildren[b].m_Score; });
	std::unordered_map<uint64_t, int> Seen;
	std::unordered_map<int, int> PerCell;
	Seen.reserve(vOrder.size() * 2);
	const int CellCap = std::max(2, m_Params.m_Beam / 10);
	std::vector<int> vSelected;
	for(int i : vOrder)
	{
		if((int)vSelected.size() >= m_Params.m_Beam)
			break;
		const SChild &Child = m_vChildren[i];
		if(!Seen.emplace(Child.m_Key, i).second)
			continue;
		int &Count = PerCell[Child.m_Cell];
		if(Count >= CellCap)
			continue;
		Count++;
		vSelected.push_back(i);
	}

	// simulate the selected children again (in parallel) to get their worlds, inputs and positions.
	// Children of the same parent are done by the same thread (see ExpandDepth)
	struct SSelSim
	{
		std::unique_ptr<CGameWorld> m_pWorld;
		std::vector<CNetObj_PlayerInput> m_vInputs;
		std::vector<vec2> m_vPath;
		CNetObj_PlayerInput m_Last = {};
		bool m_SafeStop = false;
		SSimOut m_Out;
	};
	std::vector<SSelSim> vSim(vSelected.size());
	std::vector<std::vector<int>> vGroups; // per parent: indices into vSelected
	{
		std::unordered_map<int, int> GroupOf;
		for(int k = 0; k < (int)vSelected.size(); k++)
		{
			vSim[k].m_pWorld = NewWorld();
			const int Parent = m_vChildren[vSelected[k]].m_BeamIndex;
			auto It = GroupOf.find(Parent);
			if(It == GroupOf.end())
			{
				GroupOf.emplace(Parent, (int)vGroups.size());
				vGroups.push_back({k});
			}
			else
				vGroups[It->second].push_back(k);
		}
	}
	m_Pool.Run((int)vGroups.size(), [&](int Group, int Thread) {
		(void)Thread;
		for(int k : vGroups[Group])
		{
			SSelSim &Sim = vSim[k];
			const SChild &Child = m_vChildren[vSelected[k]];
			SimAction(m_vBeam[Child.m_BeamIndex], Child.m_Action, *Sim.m_pWorld, &Sim.m_Out, &Sim.m_Last, &Sim.m_vInputs, &Sim.m_vPath);

		}
	});

	// Test partial endpoints by distance, in small parallel batches. Once a batch
	// contains a safe endpoint, more distant endpoints cannot improve it.
	std::vector<int> vStops;
	const auto &PreviousBest = m_vNodes[m_BestNode];
	// On long finish searches, probing every six-tick air state for a 150-tick
	// neutral ending dominates narrow Gores sections. Keep periodic verified
	// checkpoints; goal candidates still receive the full safety test.
	const bool CheckPartial = m_Params.m_GoalType != GOAL_FINISH || m_Tick == 0 || (m_Tick + Segment) / 30 != m_Tick / 30;
	for(int k = 0; k < (int)vSim.size(); ++k)
		if(CheckPartial && !vSim[k].m_Out.m_Dead && !vSim[k].m_Out.m_Frozen &&
			(m_BestNode == 0 || PreviousBest.m_Frozen || vSim[k].m_Out.m_Dist < PreviousBest.m_Dist - .25f))
			vStops.push_back(k);
	std::stable_sort(vStops.begin(), vStops.end(), [&](int A, int B) { return vSim[A].m_Out.m_Dist < vSim[B].m_Out.m_Dist; });
	for(int First = 0; First < (int)vStops.size() && !m_Cancel; First += 4)
	{
		const int Count = std::min(4, (int)vStops.size() - First);
		m_Pool.Run(Count, [&](int Item, int) {
			auto &Sim = vSim[vStops[First + Item]];
			Sim.m_SafeStop = CanStopSafely(*Sim.m_pWorld, Sim.m_Last);
		});
		bool Safe = false;
		for(int Item = 0; Item < Count; ++Item)
			Safe |= vSim[vStops[First + Item]].m_SafeStop;
		if(Safe)
			break;
	}
	std::vector<SBeamEntry> vNewBeam;
	vNewBeam.reserve(vSelected.size());
	for(int k = 0; k < (int)vSelected.size(); k++)
	{
		const int i = vSelected[k];
		SSelSim &Sim = vSim[k];
		const SBeamEntry &Parent = m_vBeam[m_vChildren[i].m_BeamIndex];
		SNode Node;
		Node.m_Parent = Parent.m_Node;
		Node.m_FirstInput = (int)m_vInputs.size();
		const int Num = std::min<int>((int)Sim.m_vInputs.size(), Segment);
		m_vInputs.insert(m_vInputs.end(), Sim.m_vInputs.begin(), Sim.m_vInputs.begin() + Num);
		m_vNodePath.insert(m_vNodePath.end(), Sim.m_vPath.begin(), Sim.m_vPath.begin() + std::min<int>(Num, (int)Sim.m_vPath.size()));
		while(m_vNodePath.size() < m_vInputs.size())
			m_vNodePath.push_back(m_vNodePath.empty() ? m_vNodes[0].m_Pos : m_vNodePath.back());
		Node.m_NumInputs = Num;
		Node.m_Tick = m_vNodes[Parent.m_Node].m_Tick + Num;
		Node.m_Pos = Num > 0 ? m_vNodePath.back() : m_vNodes[Parent.m_Node].m_Pos;
		Node.m_Dist = Sim.m_Out.m_Dead ? FB_INF : Sim.m_Out.m_Dist;
		m_vNodes.push_back(Node);
		const int Index = (int)m_vNodes.size() - 1;
		if(Node.m_Dist >= FB_INF * 0.5f || Sim.m_Out.m_Dead)
		{
			m_vpFreeWorlds.push_back(std::move(Sim.m_pWorld));
			continue;
		}
		SBeamEntry Entry;
		Entry.m_Node = Index;
		Entry.m_Prev = Sim.m_Last;
		if(m_Params.m_LocalizePickups && !Sim.m_vPath.empty())
			Localize(*Sim.m_pWorld, Sim.m_vPath.back());
		Entry.m_pWorld = std::move(Sim.m_pWorld);
		const bool Frozen = Sim.m_Out.m_Frozen;
		m_vNodes[Index].m_Frozen = Frozen;
		if(!Frozen && m_vNodes[Index].m_Dist < m_BestDist - 0.25f)
		{
			m_BestDist = m_vNodes[Index].m_Dist;
			m_LastImproveTick = m_Tick + Segment;
		}
		// A partial result must remain safe after TAS releases the controls,
		// including gravity, momentum and switch timers after its final input.
		{
			const SNode &Best = m_vNodes[m_BestNode];
			const bool BestBad = m_BestNode == 0 || Best.m_Frozen;
			if(!Frozen && (BestBad || m_vNodes[Index].m_Dist < Best.m_Dist - 0.25f) && Sim.m_SafeStop)
			{
				m_BestScore = m_vChildren[i].m_Score;
				m_BestNode = Index;
			}
		}
		vNewBeam.push_back(std::move(Entry));
	}
	for(SBeamEntry &Entry : m_vBeam)
		if(Entry.m_pWorld)
			m_vpFreeWorlds.push_back(std::move(Entry.m_pWorld));
	m_vBeam = std::move(vNewBeam);
	m_vChildren.clear();
	m_Tick += Segment;
	m_ResultNode = m_BestNode;
	m_Stagnating = m_Tick - m_LastImproveTick > m_Params.m_StagnationTicks / 3;

	if(m_vBeam.empty())
		Finish("dead end: no freeze-free continuation");
	else if(m_Tick >= m_Params.m_MaxTicks)
		Finish("time limit reached");
	else if(m_Tick - m_LastImproveTick > m_Params.m_StagnationTicks)
		Finish("no progress any more");
}

void CFentPlanner::GetResult(std::vector<CNetObj_PlayerInput> &vInputs, std::vector<vec2> *pvPath) const
{
	vInputs.clear();
	if(pvPath)
		pvPath->clear();
	std::vector<int> vChain;
	for(int n = m_ResultNode; n > 0 && n < (int)m_vNodes.size(); n = m_vNodes[n].m_Parent)
		vChain.push_back(n);
	std::reverse(vChain.begin(), vChain.end());
	for(int n : vChain)
	{
		const SNode &Node = m_vNodes[n];
		for(int i = 0; i < Node.m_NumInputs; i++)
		{
			vInputs.push_back(m_vInputs[Node.m_FirstInput + i]);
			if(pvPath)
				pvPath->push_back(m_vNodePath[Node.m_FirstInput + i]);
		}
	}
}

void CFentPlanner::GetBeam(std::vector<vec2> &vPositions) const
{
	std::lock_guard<std::mutex> Lock(m_PubMutex);
	vPositions = m_vPubBeam;
}

void CFentPlanner::GetBestPath(std::vector<vec2> &vPath) const
{
	std::lock_guard<std::mutex> Lock(m_PubMutex);
	vPath = m_vPubBestPath;
}

#ifndef FENTBOT_PLANNER_ONLY // (the planner alone can be built into a test program)
// =============================================================================================
// CFentBot: TAS integration, console commands, drawing
// =============================================================================================

void CFentBot::OnReset()
{
	m_Planner.Stop();
	m_Searching = false;
	m_PendingStart = false;
	m_vBeam.clear();
	m_vBestPath.clear();
	str_copy(m_aStatus, "idle");
}

void CFentBot::OnStateChange(int NewState, int OldState)
{
	// the search threads read the map: never let them run while it changes
	if(NewState != IClient::STATE_ONLINE)
		OnReset();
}

void CFentBot::OnMapLoad()
{
	OnReset();
	m_Planner.InvalidateMap();
	m_HasPoint = false;
	m_vLastResult.clear();
}

void CFentBot::PickPoint()
{
	// spectating (free view): the middle of the screen. Playing / TAS: the cursor
	vec2 Point = GameClient()->m_Camera.m_Center;
	const CTas &Tas = GameClient()->m_Tas;
	if(!GameClient()->m_Snap.m_SpecInfo.m_Active)
	{
		vec2 TeePos = GameClient()->m_LocalCharacterPos;
		if(Tas.IsActive())
			if(CCharacter *pChar = const_cast<CTas &>(Tas).TasChar())
				TeePos = pChar->Core()->m_Pos;
		Point = TeePos + GameClient()->m_Controls.m_aMousePos[g_Config.m_ClDummy];
	}
	m_Point = Point;
	m_HasPoint = true;
	str_format(m_aStatus, sizeof(m_aStatus), "point picked: %.0f %.0f (tile %d %d) - fent_point searches a way there", Point.x, Point.y, (int)(Point.x / 32.0f), (int)(Point.y / 32.0f));
}

void CFentBot::SetPoint(vec2 Point)
{
	m_Point = Point;
	m_HasPoint = true;
	str_format(m_aStatus, sizeof(m_aStatus), "point set: %.0f %.0f (tile %d %d)", Point.x, Point.y, (int)(Point.x / 32.0f), (int)(Point.y / 32.0f));
}

void CFentBot::ClearPoint()
{
	m_HasPoint = false;
	if(!IsBusy())
		str_copy(m_aStatus, "point cleared");
}

void CFentBot::ClearResult()
{
	m_vLastResult.clear();
	if(!IsBusy())
		str_copy(m_aStatus, "idle");
}

void CFentBot::StartSearch(bool ToPoint)
{
	m_Planner.Stop();
	m_Searching = false;
	m_PendingStart = false;
	m_vLastResult.clear();
	m_vBestPath.clear();
	m_vBeam.clear();
	CTas &Tas = GameClient()->m_Tas;
	if(ToPoint && !m_HasPoint)
	{
		str_copy(m_aStatus, "pick a point first (fent_pick)");
		return;
	}
	if(Tas.State() == CTas::STATE_OFF)
	{
		Tas.StartEx(false);
		if(Tas.State() != CTas::STATE_ACTIVE)
		{
			m_PendingStart = Tas.State() != CTas::STATE_OFF;
			m_PendingToPoint = ToPoint;
			str_copy(m_aStatus, m_PendingStart ? "starting the TAS..." : "the TAS could not be started");
			return;
		}
	}
	if(Tas.State() != CTas::STATE_ACTIVE)
	{
		str_copy(m_aStatus, "the TAS must be active (not playing on the server)");
		return;
	}
	Tas.SetPaused(true);
	CCharacter *pChar = Tas.TasChar();
	if(!pChar)
	{
		str_copy(m_aStatus, "the TAS tee is dead");
		return;
	}

	CFentPlanner::SParams Params;
	Params.m_GoalType = ToPoint ? CFentPlanner::GOAL_POINT : CFentPlanner::GOAL_FINISH;
	Params.m_Point = m_Point;
	Params.m_GoalRadius = 24.0f;
	Params.m_Beam = g_Config.m_ClFentBeam;
	Params.m_Branch = g_Config.m_ClFentBranch;
	Params.m_Segment = g_Config.m_ClFentSegment;
	Params.m_MaxTicks = g_Config.m_ClFentMaxTime * SERVER_TICK_SPEED;
	Params.m_StagnationTicks = g_Config.m_ClFentStagnation * SERVER_TICK_SPEED;
	g_Config.m_ClFentAvoidFreeze = 1; // compatibility setting; safety is mandatory
	Params.m_FreezeCost = (float)g_Config.m_ClFentFreezeCost;
	Params.m_Weapons = g_Config.m_ClFentWeapons != 0;
	Params.m_LocalizePickups = g_Config.m_ClTasMapPickups != 0;
	Params.m_HookLength = GameClient()->m_aTuning[g_Config.m_ClDummy].m_HookLength;
	Params.m_Threads = g_Config.m_ClFentThreads;

	CNetObj_PlayerInput Prev;
	mem_zero(&Prev, sizeof(Prev));
	Prev.m_TargetX = 1;
	const int TasSlot = Tas.ViewSlot();
	if(TasSlot < 0)
	{
		str_copy(m_aStatus, "the tee you control is not part of the TAS");
		return;
	}
	const CTas::STrack &TasTrack = Tas.m_aTracks[TasSlot];
	if(Tas.m_Tick > 0)
		Prev = CTas::TrackInput(TasTrack, Tas.m_Tick - 1);

	if(!m_Planner.Start(Collision(), Tas.m_World, TasTrack.m_Id, Prev, TasTrack.m_aWorldBase, Params))
	{
		str_format(m_aStatus, sizeof(m_aStatus), "can't search: %s", m_Planner.StopReason());
		Tas.SetStatus(m_aStatus);
		return;
	}
	m_StartSlot = TasSlot;
	m_StartTick = Tas.m_Tick;
	m_Searching = true;
	m_vBeam.clear();
	m_vBestPath.clear();
	m_vLastResult.clear();
	str_format(m_aStatus, sizeof(m_aStatus), "searching a way to the %s...", ToPoint ? "point" : "finish");
	Tas.SetStatus(m_aStatus);
}

void CFentBot::StopSearch(bool Apply)
{
	m_PendingStart = false;
	if(!m_Searching && !m_Planner.IsRunning())
		return;
	m_Planner.Stop();
	m_Searching = false;
	if(Apply && m_Planner.HasResult())
		this->Apply();
	else
		str_copy(m_aStatus, "search stopped");
}

void CFentBot::Apply()
{
	CTas &Tas = GameClient()->m_Tas;
	std::vector<CNetObj_PlayerInput> vInputs;
	std::vector<vec2> vCandidatePath;
	m_vLastResult.clear();
	m_vBestPath.clear();
	m_Planner.GetResult(vInputs, &vCandidatePath);
	if(vInputs.empty())
	{
		str_format(m_aStatus, sizeof(m_aStatus), "no safe route found (%s)", m_Planner.StopReason());
		Tas.SetStatus(m_aStatus);
		return;
	}
	if(Tas.State() != CTas::STATE_ACTIVE)
	{
		str_copy(m_aStatus, "the TAS is not active any more - result dropped");
		return;
	}
	if(Tas.m_Tick != m_StartTick)
		Tas.Goto(m_StartTick);
	if(Tas.m_Tick != m_StartTick)
	{
		str_copy(m_aStatus, "the TAS tick changed - result dropped");
		return;
	}

	const int TasSlot = Tas.ViewSlot();
	if(TasSlot < 0 || TasSlot != m_StartSlot)
	{
		str_copy(m_aStatus, "the controlled TAS track changed - result dropped");
		return;
	}
	// check: the same inputs in a copy of the real TAS world (all entities) must give the same run
	float Desync = 0.0f;
	int FreezeContacts = 0;
	bool SafeStop = false;
	{
		CGameWorld Check;
		BotDetachedCopy(Check, Tas.m_World, true);
		for(size_t i = 0; i < vInputs.size(); i++)
		{
			const auto *pPrevious = Check.GetCharacterById(Tas.m_aTracks[TasSlot].m_Id);
			const vec2 Previous = pPrevious ? pPrevious->Core()->m_Pos : vec2(0, 0);
			Tas.StepWorld(Check, m_StartTick + (int)i, TasSlot, &vInputs[i]);
			CCharacter *pChar = Check.GetCharacterById(Tas.m_aTracks[TasSlot].m_Id);
			if(!pChar)
			{
				Desync = 1e6f;
				break;
			}
			if(FreezePrediction::Frozen(*pChar) || FreezePrediction::Touches(Check, pChar->GetCid(), Previous, pChar->Core()->m_Pos))
				++FreezeContacts;
			if(i < vCandidatePath.size())
				Desync = std::max(Desync, distance(pChar->Core()->m_Pos, vCandidatePath[i]));
		}
		SafeStop = FreezePrediction::SafeAfterRelease(Check, Tas.m_aTracks[TasSlot].m_Id, vInputs.back(),
			[&](CGameWorld &World, const CNetObj_PlayerInput &Input, int Tick) { Tas.StepWorld(World, m_StartTick + (int)vInputs.size() + Tick, TasSlot, &Input); return true; });
	}

	char Hash[SHA256_MAXSTRSIZE];
	sha256_str(sha256(vInputs.data(), vInputs.size() * sizeof(vInputs[0])), Hash, sizeof(Hash));
	char Route[128];
	str_format(Route, sizeof(Route), "ticks=%d input-sha256=%s", (int)vInputs.size(), Hash);
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fent/route", Route);
	char Verification[128];
	str_format(Verification, sizeof(Verification), "native replay: ticks=%d freeze-contacts=%d desync=%.2f safe-stop=%d postroll=150", (int)vInputs.size(), FreezeContacts, Desync, SafeStop);
	Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fent/verify", Verification);
	if(FreezeContacts || Desync > 1.f || !SafeStop)
	{
		str_copy(m_aStatus, "result rejected: unsafe trajectory or no safe stop after playback");
		Tas.SetStatus(m_aStatus);
		return;
	}
	if(!m_Planner.Found() && !vCandidatePath.empty() &&
		m_Planner.StartDist() - m_Planner.DistAt(vCandidatePath.back()) < .75f)
	{
		str_copy(m_aStatus, "no further meaningful safe progress; existing run kept");
		Tas.SetStatus(m_aStatus);
		return;
	}
	// Keep the better verified route when rerunning from an existing TAS tick.
	const auto &Existing = Tas.m_aTracks[TasSlot].m_vInputs;
	if((int)Existing.size() > m_StartTick)
	{
		CGameWorld Old;
		BotDetachedCopy(Old, Tas.m_World, true);
		const int Id = Tas.m_aTracks[TasSlot].m_Id;
		int GoalTick = -1;
		bool Safe = true;
		std::vector<vec2> OldPath;
		for(int i = m_StartTick; i < (int)Existing.size(); ++i)
		{
			if(GoalTick < 0 && m_Planner.Found() && i - m_StartTick >= (int)vInputs.size())
			{
				Safe = false;
				break;
			}
			const auto *pBefore = Old.GetCharacterById(Id);
			if(!pBefore)
			{
				Safe = false;
				break;
			}
			const vec2 Before = pBefore->Core()->m_Pos;
			Tas.StepWorld(Old, i);
			const auto *pAfter = Old.GetCharacterById(Id);
			if(!pAfter || FreezePrediction::Frozen(*pAfter) || FreezePrediction::Touches(Old, Id, Before, pAfter->Core()->m_Pos))
			{
				Safe = false;
				break;
			}
			OldPath.push_back(pAfter->Core()->m_Pos);
			if(GoalTick < 0 && m_Planner.ReachesGoal(Before, pAfter->Core()->m_Pos))
				GoalTick = i - m_StartTick;
		}
		const float OldDist = OldPath.empty() ? 1e9f : m_Planner.DistAt(OldPath.back());
		const float NewDist = vCandidatePath.empty() ? 1e9f : m_Planner.DistAt(vCandidatePath.back());
		const bool BetterGoal = GoalTick >= 0 && (!m_Planner.Found() || GoalTick + 1 <= (int)vInputs.size());
		const bool BetterPartial = GoalTick < 0 && !m_Planner.Found() &&
					   (OldDist < NewDist - .25f || (std::abs(OldDist - NewDist) <= .25f && OldPath.size() <= vInputs.size()));
		if(Safe && (BetterGoal || BetterPartial))
		{
			const int Last = (int)Existing.size() - 1;
			Safe = FreezePrediction::SafeAfterRelease(Old, Id, Existing.back(),
				[&](CGameWorld &World, const CNetObj_PlayerInput &Input, int Tick) { Tas.StepWorld(World, Last + 1 + Tick, TasSlot, &Input); return true; });
			if(Safe)
			{
				m_vLastResult = std::move(OldPath);
				if(BetterGoal)
					str_format(m_aStatus, sizeof(m_aStatus), "kept existing completed run: %.2f s to goal; new result did not improve it", (GoalTick + 1) / float(SERVER_TICK_SPEED));
				else
					str_copy(m_aStatus, "kept existing safe partial run: new result did not improve progress or time");
				Tas.SetStatus(m_aStatus);
				return;
			}
		}
	}
	m_vLastResult = std::move(vCandidatePath);
	Tas.ReplaceFrom(TasSlot, Tas.m_Tick, vInputs);
	Tas.SetRecordMode(false);
	Tas.SetPaused(true);

	const float Seconds = vInputs.size() / (float)SERVER_TICK_SPEED;
	char aDesync[64] = "";
	if(Desync > 1.0f)
		str_format(aDesync, sizeof(aDesync), " | WARNING: desync %.0f px in the TAS world", std::min(Desync, 99999.0f));
	if(m_Planner.Found())
		str_format(m_aStatus, sizeof(m_aStatus), "FOUND: %.2f s (%d ticks) written to the TAS - press play (replay mode) or \"Replay on server\"%s", Seconds, (int)vInputs.size(), aDesync);
	else
		str_format(m_aStatus, sizeof(m_aStatus), "goal not reached (%s), safe partial run %.2f s written to the TAS, %.0f tiles left%s", m_Planner.StopReason(), Seconds, m_Planner.BestDist(), aDesync);
	GameClient()->m_Tas.SetStatus(m_aStatus);
}

void CFentBot::OnRender()
{
	if(Client()->State() != IClient::STATE_ONLINE)
		return;
	CTas &Tas = GameClient()->m_Tas;
	if(m_PendingStart)
	{
		if(Tas.State() == CTas::STATE_ACTIVE)
		{
			m_PendingStart = false;
			StartSearch(m_PendingToPoint);
		}
		else if(Tas.State() != CTas::STATE_WAIT_SPAWN)
		{
			m_PendingStart = false;
			str_copy(m_aStatus, "the TAS could not be started");
		}
	}

	// m_Searching, not m_Planner.IsRunning(): the search thread usually ends between two frames, the
	// old check then skipped this block and the result was never written into the TAS
	if(m_Searching)
	{
		if(Tas.State() != CTas::STATE_ACTIVE)
		{
			m_Planner.Stop();
			m_Searching = false;
			str_copy(m_aStatus, "search stopped: the TAS was stopped");
		}
		else
		{
			Tas.SetPaused(true);
			const bool Running = m_Planner.Step();
			const int64_t Now = time_get();
			if(!Running || Now - m_LastDrawUpdate > time_freq() / 10)
			{
				m_LastDrawUpdate = Now;
				m_Planner.GetBeam(m_vBeam);
				m_Planner.GetBestPath(m_vBestPath);
			}
			if(!Running)
			{
				m_Searching = false;
				m_vBeam.clear();
				Apply();
			}
			else
				str_format(m_aStatus, sizeof(m_aStatus), "searching: %.1f s of game time | %.0f -> %.0f tiles | %d nodes, %d sims, %.0f s",
					m_Planner.SearchTick() / (float)SERVER_TICK_SPEED, m_Planner.StartDist(), m_Planner.BestDist(), m_Planner.NumNodes(), m_Planner.NumSims(), m_Planner.ElapsedMs() / 1000.0f);
		}
	}

	if(g_Config.m_ClFentDraw && (Tas.IsRunning() || m_HasPoint))
		RenderWorld();
	if(m_Searching || m_PendingStart)
		RenderHud();
}

void CFentBot::RenderWorld()
{
	const CCamera &Camera = GameClient()->m_Camera;
	Graphics()->MapScreenToInterface(Camera.m_Center.x, Camera.m_Center.y, Camera.m_Zoom);
	Graphics()->TextureClear();
	std::vector<IGraphics::CLineItem> vLines;
	const bool Running = m_Searching;

	// best run so far (running) / the last result (orange)
	const std::vector<vec2> &vPath = Running ? m_vBestPath : m_vLastResult;
	if(vPath.size() >= 2 && (Running || GameClient()->m_Tas.IsActive()))
	{
		for(size_t i = 1; i < vPath.size(); i++)
			vLines.emplace_back(vPath[i - 1], vPath[i]);
		Graphics()->LinesBegin();
		if(Running)
			Graphics()->SetColor(0.2f, 1.0f, 1.0f, 0.9f);
		else
			Graphics()->SetColor(1.0f, 0.6f, 0.1f, 0.6f);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	}
	// beam
	if(Running && !m_vBeam.empty())
	{
		vLines.clear();
		for(const vec2 &P : m_vBeam)
		{
			vLines.emplace_back(P - vec2(3.0f, 3.0f), P + vec2(3.0f, 3.0f));
			vLines.emplace_back(P - vec2(3.0f, -3.0f), P + vec2(3.0f, -3.0f));
		}
		Graphics()->LinesBegin();
		Graphics()->SetColor(1.0f, 1.0f, 1.0f, 0.7f);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	}
	// picked point
	if(m_HasPoint)
	{
		vLines.clear();
		const vec2 P = m_Point;
		const float r = 24.0f;
		for(int k = 0; k < 24; k++)
		{
			const float a0 = k * 2.0f * 3.14159265f / 24.0f, a1 = (k + 1) * 2.0f * 3.14159265f / 24.0f;
			vLines.emplace_back(P + vec2(std::cos(a0), std::sin(a0)) * r, P + vec2(std::cos(a1), std::sin(a1)) * r);
		}
		vLines.emplace_back(P - vec2(10.0f, 0.0f), P + vec2(10.0f, 0.0f));
		vLines.emplace_back(P - vec2(0.0f, 10.0f), P + vec2(0.0f, 10.0f));
		Graphics()->LinesBegin();
		Graphics()->SetColor(1.0f, 0.2f, 1.0f, 1.0f);
		Graphics()->LinesDraw(vLines.data(), vLines.size());
		Graphics()->LinesEnd();
	}
}

void CFentBot::RenderHud()
{
	const float Height = 300.0f;
	const float Width = Height * Graphics()->ScreenAspect();
	Graphics()->MapScreen(0.0f, 0.0f, Width, Height);
	const char *pTitle = "FentBot: поиск пути...  (fent_stop = взять лучший найденный)";
	const float TitleSize = 9.0f;
	TextRender()->TextColor(0.3f, 1.0f, 1.0f, 1.0f);
	TextRender()->Text((Width - TextRender()->TextWidth(TitleSize, pTitle)) / 2.0f, 34.0f, TitleSize, pTitle);
	TextRender()->TextColor(1.0f, 1.0f, 1.0f, 1.0f);
	const float Size = 6.5f;
	TextRender()->Text((Width - TextRender()->TextWidth(Size, m_aStatus)) / 2.0f, 46.0f, Size, m_aStatus);
	TextRender()->TextColor(TextRender()->DefaultTextColor());
}

// ---------------- console ----------------

void CFentBot::ConFinish(IConsole::IResult *pResult, void *pUserData) { ((CFentBot *)pUserData)->StartSearch(false); }
void CFentBot::ConPoint(IConsole::IResult *pResult, void *pUserData) { ((CFentBot *)pUserData)->StartSearch(true); }
void CFentBot::ConPick(IConsole::IResult *pResult, void *pUserData) { ((CFentBot *)pUserData)->PickPoint(); }
void CFentBot::ConStop(IConsole::IResult *pResult, void *pUserData)
{
	((CFentBot *)pUserData)->StopSearch(pResult->NumArguments() ? pResult->GetInteger(0) != 0 : true);
}

void CFentBot::OnConsoleInit()
{
	Console()->Register("fent_target", "ff[x y]", CFGFLAG_CLIENT, [](IConsole::IResult *pResult, void *pData) { static_cast<CFentBot *>(pData)->SetPoint(vec2(pResult->GetFloat(0), pResult->GetFloat(1))); }, this, "Set the FentBot target in world coordinates");
	Console()->Register("fent_status", "", CFGFLAG_CLIENT, [](IConsole::IResult *, void *pData) {
        auto *p = static_cast<CFentBot *>(pData);
        char Line[256];
	str_format(Line, sizeof(Line), "status=%s busy=%d found=%d ticks=%d sims=%d avoid-freeze=%d elapsed-ms=%.2f threads=%d", p->m_aStatus, p->IsBusy(), p->m_Planner.Found(), p->IsBusy() ? 0 : p->m_Planner.ResultTicks(), p->m_Planner.NumSims(), 1, p->m_Planner.ElapsedMs(), p->m_Planner.NumThreads());
	p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fent/status", Line);
	auto &Tas = p->GameClient()->m_Tas;
	if(const auto *pChar = Tas.TasChar())
	{
            str_format(Line, sizeof(Line), "tas-tick=%d x=%.2f y=%.2f frozen=%d result-points=%d", Tas.CurrentTick(), pChar->Core()->m_Pos.x, pChar->Core()->m_Pos.y, FreezePrediction::Frozen(*pChar), (int)p->m_vLastResult.size());
            p->Console()->Print(IConsole::OUTPUT_LEVEL_STANDARD, "fent/state", Line);
        } }, this, "Report FentBot native planner state");
	Console()->Register("fent_finish", "", CFGFLAG_CLIENT, ConFinish, this, "FentBot: search a TAS run from the current TAS tick to the finish");
	Console()->Register("fent_point", "", CFGFLAG_CLIENT, ConPoint, this, "FentBot: search a TAS run to the picked point (fent_pick)");
	Console()->Register("fent_pick", "", CFGFLAG_CLIENT, ConPick, this, "FentBot: pick the target point (spectating: screen center, else: the cursor)");
	Console()->Register("fent_stop", "?i[apply]", CFGFLAG_CLIENT, ConStop, this, "FentBot: stop the search (1 = write the best run found so far into the TAS)");
}
#endif
