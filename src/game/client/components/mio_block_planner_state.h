#ifndef GAME_CLIENT_COMPONENTS_MIO_BLOCK_PLANNER_STATE_H
#define GAME_CLIENT_COMPONENTS_MIO_BLOCK_PLANNER_STATE_H
#include <generated/protocol.h>
#include <array>
namespace MioBlock
{
constexpr int HORIZON = 27;
constexpr int INTERVAL = 2;
struct SState
{
	int m_Tick = -1;
	int m_Evaluated = 0;
	int m_Compensation = 0;
	bool m_HasPlan = false;
	std::array<CNetObj_PlayerInput, HORIZON> m_Plan{};
};

}
#endif
