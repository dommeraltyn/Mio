#ifndef GAME_CLIENT_MIO_FLY_CONTROLLER_H
#define GAME_CLIENT_MIO_FLY_CONTROLLER_H
#include <generated/protocol.h>

#include <game/client/prediction/gameworld.h>

#include <array>

class CMioFlyController
{
public:
	enum ETechnique
	{
		AUTO,
		HAMMER,
		PSEUDO,
		KINTA,
		SPEED,
		HOOK,
		HAMMERHIT,
		DEEP,
		ROCKET,
		SHOTGUN,
		JETPACK
	};
	struct SRequest
	{
		int m_MainId = -1, m_DummyId = -1, m_Technique = AUTO;
		bool m_Copy = false, m_Triple = false, m_Aled = false;
		std::array<int, 63> m_aChain{};
		int m_ChainCount = 0;
		vec2 m_Goal;
		CNetObj_PlayerInput m_Main{}, m_Dummy{};
	};
	struct SResult
	{
		CNetObj_PlayerInput m_Main{}, m_Dummy{};
		int m_Technique = PSEUDO, m_Candidates = 0;
		int m_StyleIndex = 0, m_Action = 0;
		int m_UpperId = -1, m_AledStage = 0;
		bool m_SettingUp = false;
		std::array<CNetObj_PlayerInput, MAX_CLIENTS> m_aChainInputs{};
		std::array<bool, MAX_CLIENTS> m_aChainControlled{};
		float m_Cost = 0, m_Milliseconds = 0;
		bool m_Unavailable = false;
	};
	bool Step(CGameWorld &World, const SRequest &Request, SResult &Result);
	void Reset();
	const SResult &Result() const { return m_Result; }
	static const char *Name(int Technique);
	static void ChainInput(CGameWorld &World, int Id, int NextId, int PreviousId, CNetObj_PlayerInput &Input);
	int ResultTick() const { return m_Tick; }

public:
	struct SFlightState
	{
		bool m_SettingUp = true;
		int m_AledStage = 0, m_AledTicks = 0, m_Side = 0;
		float m_Near = 0, m_Far = 0;
		vec2 m_Anchor = vec2(0, 0);
	};

private:
	bool Solve(CGameWorld &World, const SRequest &Request, SResult &Result);
	SFlightState m_Flight;
	SResult m_SearchResult;
	int m_RoleMain = -1, m_RoleDummy = -1, m_UpperId = -1;
	CGameWorld m_Simulation;
	SResult m_Result;
	int m_Tick = -1, m_MainId = -1, m_DummyId = -1, m_Requested = -1;
	bool m_Copy = false, m_Triple = false, m_Aled = false;
	int m_CopyDirection = 0;
	vec2 m_Goal;
	std::array<int, 63> m_aChain{};
	int m_ChainCount = 0;
};
#endif
