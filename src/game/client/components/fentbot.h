/* (c) DDNet TAS mod. See licence.txt in the root of the distribution for more information. */
#ifndef GAME_CLIENT_COMPONENTS_FENTBOT_H
#define GAME_CLIENT_COMPONENTS_FENTBOT_H

// FentBot: an offline path finder for the TAS.
//
// You stand anywhere in the TAS, press "find path" and the bot searches a complete input sequence to
// the finish (or to a point you picked) with the real DDNet physics of the TAS world. It is not a
// real-time bot: it may think for many seconds, the result is written into the TAS recording and can
// be watched / edited / played on the server like your own recording.
//
// Search (CFentPlanner):
//  * beam search over short input segments (cl_fent_segment ticks): walk left / right / none, jump,
//    hold / release the hook, new hooks at every angle that grabs hookable ground, grenade rocket
//    jumps, shotgun and laser shots (the laser can unfreeze you) and a few random segments
//  * every segment is simulated with the physics code of the client prediction (the same world the
//    TAS runs in), so the found run is exactly reproducible in the TAS
//  * the nodes are rated by the geodesic distance to the goal (Dijkstra on the map, freeze is
//    forbidden), the speed towards the goal and a freeze penalty. Similar states
//    (position / speed / hook / jumps) are merged and every tile keeps only a few nodes, so the beam
//    stays diverse and doesn't get stuck in one pocket
//  * stops at the goal, after cl_fent_max_time seconds of game time or when there was no progress
//    for cl_fent_stagnation seconds (only a partial run with a verified safe stop is used)
// The same planner is used by the autopilot when it is stuck ("deep search").

#include <base/vmath.h>

#include <engine/console.h>

#include <game/client/component.h>
#include <game/client/prediction/gameworld.h>
#include <generated/protocol.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

class CCharacter;
class CCollision;

// small thread pool: Run(N, Fn) calls Fn(Item, Thread) for every item, the caller works as thread 0
class CFentPool
{
public:
	~CFentPool() { Resize(1); }
	void Resize(int NumThreads);
	int Size() const { return (int)m_vThreads.size() + 1; }
	void Run(int NumItems, const std::function<void(int, int)> &Fn);

private:
	std::vector<std::thread> m_vThreads;
	std::mutex m_Mutex;
	std::condition_variable m_WakeCv;
	std::condition_variable m_DoneCv;
	const std::function<void(int, int)> *m_pFn = nullptr;
	int m_NumItems = 0;
	std::atomic<int> m_NextItem{0};
	int m_Active = 0;
	unsigned m_Generation = 0;
	bool m_Quit = false;
	void Work(int Thread);
	void HelperMain(int Thread, unsigned Seen);
};

class CFentPlanner
{
public:
	enum
	{
		GOAL_FINISH = 0, // any finish tile
		GOAL_POINT, // within m_GoalRadius of m_Point
		GOAL_PROGRESS, // the geodesic distance to the finish is m_ProgressTiles smaller than at the start (or finish)
	};

	struct SParams
	{
		int m_GoalType = GOAL_FINISH;
		vec2 m_Point = vec2(0.0f, 0.0f);
		float m_GoalRadius = 24.0f;
		float m_ProgressTiles = 8.0f;
		int m_Beam = 48;
		int m_Branch = 48;
		int m_Segment = 6;
		int m_MaxTicks = 3000;
		int m_StagnationTicks = 400;
		float m_FreezeCost = 25.0f; // extra tiles for every freeze tile in the distance field
		bool m_Weapons = true;
		bool m_LocalizePickups = false; // the root world contains ALL pickups of the map: keep only the near ones
		float m_HookLength = 380.0f;
		float m_Clearance = 0.0f; // penalty for ending a move right next to freeze (score units, 32 = 1 tile)
		int m_Threads = 0; // 0 = up to four workers, with headroom for gameplay
	};

	CFentPlanner();
	~CFentPlanner();

	// Root: the world before the first input. PrevNorm: the last input before it (counters in the same
	// normalised space as the result). pBase: counter base (fire, next, prev) added to get world input
	bool Start(CCollision *pCollision, CGameWorld &Root, int LocalId, const CNetObj_PlayerInput &PrevNorm, const int *pBase, const SParams &Params);
	void Stop();
	// the map changed: analyse it again on the next Start (the collision object is reused between maps)
	void InvalidateMap()
	{
		m_vCells.clear();
		m_FieldGoalType = -1;
	}
	// The search runs on background threads (it never blocks the game). Step only polls: returns true
	// while the search still runs. BudgetMs is ignored (kept for compatibility).
	bool Step(float BudgetMs = 0.0f);

	bool IsRunning() const { return m_Busy.load(std::memory_order_acquire); }
	bool Found() const { return m_FoundGoal.load(); } // the goal was reached
	bool HasResult() const { return m_ResultNode.load() > 0; }
	int SearchTick() const { return m_PubTick.load(); }
	int ResultTicks() const; // only when not running
	int NumNodes() const { return m_PubNodes.load(); }
	int NumSims() const { return m_NumSims.load(); }
	int NumThreads() const { return m_Pool.Size(); }
	float StartDist() const { return m_StartDist; }
	float BestDist() const { return m_PubBestDist.load(); }
	float ElapsedMs() const { return m_PubElapsedMs.load(); }
	const char *StopReason() const { return m_aStopReason; } // only when not running
	float DistAt(vec2 Pos) const { return FieldAt(Pos); }
	bool ReachesGoal(vec2 From, vec2 To) const { return IsGoal(From, To); }

	// the input sequence to the goal (or to the best node) and the positions after every input (only when not running)
	void GetResult(std::vector<CNetObj_PlayerInput> &vInputs, std::vector<vec2> *pvPath) const;
	// current beam (for drawing)
	void GetBeam(std::vector<vec2> &vPositions) const;
	void GetBestPath(std::vector<vec2> &vPath) const;

private:
	enum
	{
		CELL_AIR = 0,
		CELL_SOLID,
		CELL_FREEZE,
		CELL_DEATH,
		CELL_TELE, // the prediction doesn't teleport: a run through a teleporter would desync on the server
	};
	enum
	{
		AHOOK_RELEASE = 0,
		AHOOK_HOLD,
		AHOOK_NEW,
	};

	struct SAction
	{
		int8_t m_Dir = 0;
		bool m_Jump = false;
		int8_t m_Hook = AHOOK_RELEASE;
		bool m_NeedRelease = false; // AHOOK_NEW while the hook is not idle: release for one tick first
		float m_HookAngle = 0.0f;
		int8_t m_Weapon = -1; // switch to it, fire once
		float m_FireAngle = 0.0f;
		bool m_Frozen = false; // node is frozen: no input
	};

	struct SNode
	{
		int m_Parent = -1;
		int m_Tick = 0; // ticks from the root after this node
		int m_FirstInput = 0; // index into m_vInputs
		int m_NumInputs = 0;
		vec2 m_Pos = vec2(0.0f, 0.0f);
		float m_Dist = 1e9f;
		bool m_Frozen = false;
	};

	struct SBeamEntry
	{
		int m_Node = 0;
		std::unique_ptr<CGameWorld> m_pWorld;
		CNetObj_PlayerInput m_Prev = {};
	};

	struct SChild
	{
		int m_BeamIndex = 0;
		int m_ActionOrder = 0;
		SAction m_Action;
		float m_Score = 0.0f;
		float m_Dist = 0.0f;
		uint64_t m_Key = 0;
		int m_Cell = 0;
		int m_GoalTick = -1; // tick inside the segment when the goal was reached
		bool m_Frozen = false;
	};

	struct SThreadData
	{
		CGameWorld m_World;
		std::vector<SAction> m_vActions;
		std::vector<SChild> m_vChildren;
		unsigned m_Rng = 1;
	};

	struct SSimOut
	{
		bool m_Dead = false;
		int m_GoalTick = -1;
		float m_Score = 0.0f;
		float m_Dist = 0.0f;
		uint64_t m_Key = 0;
		int m_Cell = 0;
		bool m_Frozen = false;
	};

	struct SMapPickup
	{
		vec2 m_Pos;
		int m_Type;
		int m_SubType;
	};

	// map
	CCollision *m_pCollision = nullptr;
	int m_Width = 0;
	int m_Height = 0;
	std::vector<uint8_t> m_vCells;
	std::vector<uint8_t> m_vFinish;
	std::vector<float> m_vFreezeDist;
	std::vector<SMapPickup> m_vMapPickups;
	std::vector<float> m_vField;
	int m_FieldGoalType = -1;
	int m_FieldGoalCell = -1;
	float m_FieldFreezeCost = -1.0f;
	void AnalyzeMap();
	void BuildField();
	int CellIndex(vec2 Pos) const;
	float FieldAt(vec2 Pos) const;
	vec2 FieldGradient(vec2 Pos) const;
	float FreezeDistAt(vec2 Pos) const;
	bool IsGoal(vec2 PrevPos, vec2 Pos) const;

	// search
	SParams m_Params;
	int m_LocalId = -1;
	int m_aBase[3] = {0, 0, 0};
	bool m_Running = false; // search thread only
	std::atomic<bool> m_Busy{false}; // from Start until the search thread is completely done
	std::atomic<bool> m_Cancel{false};
	std::atomic<bool> m_FoundGoal{false};
	int m_Tick = 0;
	std::atomic<int> m_NumSims{0};
	std::atomic<int> m_ResultNode{0}; // node index of the result (0 = root)
	std::atomic<int> m_PubTick{0};
	std::atomic<int> m_PubNodes{0};
	std::atomic<float> m_PubBestDist{0.0f};
	std::atomic<float> m_PubElapsedMs{0.0f};
	std::thread m_SearchThread;
	CFentPool m_Pool;
	std::vector<std::unique_ptr<SThreadData>> m_vpThreadData;
	mutable std::mutex m_PubMutex;
	std::vector<vec2> m_vPubBeam;
	std::vector<vec2> m_vPubBestPath;
	int m_ResultTicks = 0; // ticks of the result (goal: the tick the goal was reached)
	float m_StartDist = 0.0f;
	float m_BestDist = 1e9f;
	float m_BestScore = 1e9f;
	int m_BestNode = 0;
	int m_LastImproveTick = 0;
	bool m_Stagnating = false; // search thread: no progress for a while, explore more
	float m_ElapsedMs = 0.0f;
	unsigned m_Rng = 1;
	char m_aStopReason[128] = "";
	std::vector<SNode> m_vNodes;
	std::vector<CNetObj_PlayerInput> m_vInputs;
	std::vector<vec2> m_vNodePath; // positions of all inputs (parallel to m_vInputs)
	std::vector<SBeamEntry> m_vBeam;
	std::vector<SChild> m_vChildren;
	std::vector<std::unique_ptr<CGameWorld>> m_vpFreeWorlds;

	static float RandFloat(unsigned &Rng);
	std::unique_ptr<CGameWorld> NewWorld();
	void Localize(CGameWorld &World, vec2 Center);
	void GenerateActions(CCharacter *pChar, const CNetObj_PlayerInput &Prev, std::vector<SAction> &vActions, unsigned &Rng) const;
	void BuildInput(const SAction &Action, int t, const CCharacter *pChar, CNetObj_PlayerInput &Io) const;
	void StepWorld(CGameWorld &World, const CNetObj_PlayerInput &Norm) const;
	bool CanStopSafely(CGameWorld &World, const CNetObj_PlayerInput &Last) const;
	// simulates the action from the world of the beam entry. pWorld = world to simulate in (is overwritten).
	// pvInputs / pvPath: record the used inputs and positions
	void SimAction(const SBeamEntry &Entry, const SAction &Action, CGameWorld &World, SSimOut *pOut, CNetObj_PlayerInput *pLast,
		std::vector<CNetObj_PlayerInput> *pvInputs, std::vector<vec2> *pvPath);
	void SearchMain();
	void ExpandDepth();
	void FinishDepth();
	void Finish(const char *pReason); // search thread: ends the search
	void ReleaseBeam();
	void Publish(bool Force = false);
	int64_t m_LastPublish = 0;
};

class CFentBot : public CComponent
{
public:
	int Sizeof() const override { return sizeof(*this); }
	void OnReset() override;
	void OnMapLoad() override;
	void OnStateChange(int NewState, int OldState) override;
	void OnConsoleInit() override;
	void OnRender() override; // called from CFreezeBars::OnRender

	bool IsSearching() const { return m_Searching; }
	bool HasPoint() const { return m_HasPoint; }
	vec2 Point() const { return m_Point; }
	const char *StatusText() const { return m_aStatus; }

	void StartSearch(bool ToPoint);
	void PickPoint();
	void StopSearch(bool Apply);

	// used by the ClickGUI page (menus_settings_fentbot.cpp)
	bool IsPending() const { return m_PendingStart; }
	bool IsBusy() const { return m_PendingStart || m_Searching; }
	const CFentPlanner &Planner() const { return m_Planner; }
	bool HasLastResult() const { return !m_vLastResult.empty(); }
	int LastResultTicks() const { return (int)m_vLastResult.size(); }
	void SetPoint(vec2 Point);
	void ClearPoint();
	void ClearResult();

private:
	CFentPlanner m_Planner;
	bool m_HasPoint = false;
	vec2 m_Point = vec2(0.0f, 0.0f);
	bool m_Searching = false; // a search was started and its result is not applied yet
	bool m_PendingStart = false; // the TAS had to be started first
	bool m_PendingToPoint = false;
	int m_StartSlot = -1;
	int m_StartTick = 0; // TAS tick the search started at
	std::vector<vec2> m_vBeam;
	std::vector<vec2> m_vBestPath;
	std::vector<vec2> m_vLastResult;
	int64_t m_LastDrawUpdate = 0;
	char m_aStatus[256] = "idle";

	void Apply();
	void RenderWorld();
	void RenderHud();

	static void ConFinish(IConsole::IResult *pResult, void *pUserData);
	static void ConPoint(IConsole::IResult *pResult, void *pUserData);
	static void ConPick(IConsole::IResult *pResult, void *pUserData);
	static void ConStop(IConsole::IResult *pResult, void *pUserData);
};

#endif
